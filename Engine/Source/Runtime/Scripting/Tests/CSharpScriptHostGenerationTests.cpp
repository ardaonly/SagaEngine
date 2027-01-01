// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostGenerationTests.cpp
/// @brief C# script host tests for runtime configuration and verified script
///        generations.

#include <SagaEngine/Scripting/CSharpScriptHost.hpp>
#include "CSharpScriptHostTestsSupport.h"
#include <SagaEngine/Scripting/ScriptLifecycleService.hpp>
#include <SagaEngine/UI/CSharpUiNamedActionHandler.h>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cstdlib>
using namespace CSharpScriptHostTestsSupport;

namespace
{
using SagaEngine::Scripting::ScriptHostDiagnostics::AssemblyLoadFailed;

using SagaEngine::Scripting::ScriptHostDiagnostics::RuntimeConfigInvalid;
using SagaEngine::Scripting::ScriptHostDiagnostics::RuntimeConfigMissing;

} // namespace

TEST(CSharpScriptHostTests, HostReportsMissingRuntimeConfigDefensively)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_missing_runtimeconfig");
    std::filesystem::remove(packageRoot / "Build" / "Artifacts" / "Scripts" /
        "CSharpScriptHostFixture.scripts.runtimeconfig.json");

    CSharpScriptHost host(HostOptions());
    const auto result = host.LoadPackage(MakePackageRequest(packageRoot));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, RuntimeConfigMissing);
}

TEST(CSharpScriptHostTests, HostReportsInvalidRuntimeConfigDefensively)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_invalid_runtimeconfig");
    WriteFile(
        packageRoot / "Build" / "Artifacts" / "Scripts" /
            "CSharpScriptHostFixture.scripts.runtimeconfig.json",
        "{ invalid json");

    CSharpScriptHost host(HostOptions());
    const auto result = host.LoadPackage(MakePackageRequest(packageRoot));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, RuntimeConfigInvalid);
}

TEST(CSharpScriptHostTests, HostReportsMissingAssemblyDefensively)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_missing_assembly");
    std::filesystem::remove(packageRoot / "Build" / "Artifacts" / "Scripts" /
        "CSharpScriptHostFixture.scripts.dll");

    CSharpScriptHost host(HostOptions());
    const auto result = host.LoadPackage(MakePackageRequest(packageRoot));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, AssemblyLoadFailed);
}

TEST(CSharpScriptHostTests, VerifiedGenerationLoadsExactManifestSet)
{
    auto fixture = CreateVerifiedGeneration("saga_verified_generation_valid");
    CSharpScriptHost host(HostOptions());

    const auto result = host.LoadVerifiedGeneration(fixture.request);

    ASSERT_TRUE(result.Succeeded()) << DescribeDiagnostics(result.diagnostics);
}

TEST(CSharpScriptHostTests, VerifiedGenerationRejectsTamperedAssemblyManifest)
{
    auto fixture = CreateVerifiedGeneration("saga_verified_generation_tampered");
    WriteFile(fixture.request.assemblyManifest.path, "{}\n");
    CSharpScriptHost host(HostOptions());

    const auto result = host.LoadVerifiedGeneration(fixture.request);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.front().diagnostic.code.value,
        SagaEngine::Scripting::ScriptHostDiagnostics::ArtifactHashMismatch);
}

TEST(CSharpScriptHostTests, VerifiedGenerationRejectsManifestIdentityMismatch)
{
    auto fixture = CreateVerifiedGeneration("saga_verified_generation_identity");
    auto manifest = ReadJson(fixture.request.behaviorManifest);
    manifest["sourceSetHash"] = "sha256:another-source-set";
    RewriteVerifiedJson(fixture.request.behaviorManifest, manifest);
    CSharpScriptHost host(HostOptions());

    const auto result = host.LoadVerifiedGeneration(fixture.request);

    ASSERT_FALSE(result.Succeeded());
    EXPECT_EQ(result.diagnostics.front().diagnostic.code.value,
        SagaEngine::Scripting::ScriptHostDiagnostics::BehaviorManifestMismatch);
}

TEST(CSharpScriptHostTests, VerifiedGenerationRejectsUngrantableBehaviorCapability)
{
    auto fixture = CreateVerifiedGeneration("saga_verified_generation_capability");
    auto manifest = ReadJson(fixture.request.behaviorManifest);
    manifest["behaviors"][0]["capabilities"].push_back("Gameplay.Unverified");
    RewriteVerifiedJson(fixture.request.behaviorManifest, manifest);
    CSharpScriptHost host(HostOptions());

    const auto result = host.LoadVerifiedGeneration(fixture.request);

    ASSERT_FALSE(result.Succeeded());
    EXPECT_EQ(result.diagnostics.front().diagnostic.code.value,
        SagaEngine::Scripting::ScriptHostDiagnostics::CapabilityGrantUnexpected);
}

TEST(CSharpScriptHostTests, VerifiedGenerationRejectsDuplicateBehaviorAndActionIdentities)
{
    auto behaviorFixture = CreateVerifiedGeneration("saga_verified_generation_duplicate_behavior");
    auto behaviors = ReadJson(behaviorFixture.request.behaviorManifest);
    behaviors["behaviors"].push_back(behaviors["behaviors"][0]);
    RewriteVerifiedJson(behaviorFixture.request.behaviorManifest, behaviors);
    CSharpScriptHost behaviorHost(HostOptions());
    const auto behaviorResult = behaviorHost.LoadVerifiedGeneration(behaviorFixture.request);
    ASSERT_FALSE(behaviorResult.Succeeded());
    EXPECT_EQ(behaviorResult.diagnostics.front().diagnostic.code.value,
        SagaEngine::Scripting::ScriptHostDiagnostics::ManifestInvalid);

    auto actionFixture = CreateVerifiedGeneration("saga_verified_generation_duplicate_action");
    auto actions = ReadJson(actionFixture.request.namedActionManifest);
    actions["actions"].push_back(actions["actions"][0]);
    RewriteVerifiedJson(actionFixture.request.namedActionManifest, actions);
    CSharpScriptHost actionHost(HostOptions());
    const auto actionResult = actionHost.LoadVerifiedGeneration(actionFixture.request);
    ASSERT_FALSE(actionResult.Succeeded());
    EXPECT_EQ(actionResult.diagnostics.front().diagnostic.code.value,
        SagaEngine::Scripting::ScriptHostDiagnostics::ManifestInvalid);
}

TEST(CSharpScriptHostTests, VerifiedGenerationRejectsRuntimeBridgeMismatch)
{
    auto fixture = CreateVerifiedGeneration("saga_verified_generation_bridge");
    fixture.request.runtimeBridgeHash = "sha256:wrong-runtime-bridge";
    auto assembly = ReadJson(fixture.request.assemblyManifest);
    assembly["runtimeBridgeHash"] = fixture.request.runtimeBridgeHash;
    RewriteVerifiedJson(fixture.request.assemblyManifest, assembly);
    CSharpScriptHost host(HostOptions());

    const auto result = host.LoadVerifiedGeneration(fixture.request);

    ASSERT_FALSE(result.Succeeded());
    EXPECT_EQ(result.diagnostics.front().diagnostic.code.value,
        SagaEngine::Scripting::ScriptHostDiagnostics::ArtifactHashMismatch);
}

TEST(CSharpScriptHostTests, VerifiedGenerationRejectsMalformedManifestFieldTypes)
{
    auto fixture = CreateVerifiedGeneration("saga_verified_generation_field_types");
    auto behaviors = ReadJson(fixture.request.behaviorManifest);
    behaviors["behaviors"][0] = 7;
    RewriteVerifiedJson(fixture.request.behaviorManifest, behaviors);
    CSharpScriptHost host(HostOptions());

    const auto result = host.LoadVerifiedGeneration(fixture.request);

    ASSERT_FALSE(result.Succeeded());
    EXPECT_EQ(result.diagnostics.front().diagnostic.code.value,
        SagaEngine::Scripting::ScriptHostDiagnostics::ManifestInvalid);
}

TEST(CSharpScriptHostTests, VerifiedGenerationRejectsMissingNamedActionAttributeMapping)
{
    auto fixture = CreateVerifiedGeneration("saga_verified_generation_action_mapping");
    auto actions = ReadJson(fixture.request.namedActionManifest);
    actions["actions"][0].erase("attributeTypeId");
    RewriteVerifiedJson(fixture.request.namedActionManifest, actions);
    CSharpScriptHost host(HostOptions());

    const auto result = host.LoadVerifiedGeneration(fixture.request);

    ASSERT_FALSE(result.Succeeded());
    EXPECT_EQ(result.diagnostics.front().diagnostic.code.value,
        SagaEngine::Scripting::ScriptHostDiagnostics::ManifestInvalid);
}

TEST(CSharpScriptHostTests, VerifiedGenerationRejectsWrongReferenceIdentity)
{
    auto fixture = CreateVerifiedGeneration("saga_verified_generation_reference_identity");
    fixture.request.referenceManifestHash = "sha256:other-references";
    CSharpScriptHost host(HostOptions());

    const auto result = host.LoadVerifiedGeneration(fixture.request);

    ASSERT_FALSE(result.Succeeded());
    EXPECT_EQ(result.diagnostics.front().diagnostic.code.value,
        SagaEngine::Scripting::ScriptHostDiagnostics::ReferenceIdentityMismatch);
}
