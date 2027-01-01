// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostTestsSupport.h
/// @brief The fixtures and helpers the tests split out of CSharpScriptHostTests.cpp share.

#pragma once

#include <SagaEngine/Scripting/CSharpScriptHost.hpp>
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

namespace CSharpScriptHostTestsSupport
{

using SagaEngine::Scripting::CSharpScriptHost;
using SagaEngine::Scripting::CSharpScriptHostOptions;
using SagaEngine::Scripting::ISagaScriptWorld;
using SagaEngine::Scripting::ScriptClassId;

using SagaEngine::Scripting::ScriptEntityHandle;

using SagaEngine::Scripting::ScriptInstanceCreateRequest;
using SagaEngine::Scripting::ScriptInstanceHandle;
using SagaEngine::Scripting::ScriptLifecycleService;
using SagaEngine::Scripting::ScriptLogEvent;
using SagaEngine::Scripting::ScriptPackageLoadRequest;

using SagaEngine::Scripting::VerifiedScriptFile;
using SagaEngine::Scripting::VerifiedScriptGenerationLoadRequest;
using SagaEngine::UI::CSharpUiNamedActionHandler;

using SagaEngine::UI::UiActionId;

using SagaEngine::UI::UiElementId;
using SagaEngine::UI::UiEventType;
using SagaEngine::UI::UiNamedActionContext;

using SagaEngine::UI::UiScreenId;

constexpr const char* kTransformReadWriteCapability = "World.Transform.ReadWrite";

[[nodiscard]] inline std::filesystem::path TempPackageRoot(const char* name)
{
    const auto root = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    return root;
}

inline void WriteFile(const std::filesystem::path& path, const std::string& contents)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path);
    output << contents;
}

[[nodiscard]] inline std::string Sha256Hex(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    using EvpContext = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;
    EvpContext context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    EXPECT_TRUE(context != nullptr);
    EXPECT_EQ(EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr), 1);

    std::array<char, 8192> buffer{};
    while (input.good())
    {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        if (count > 0)
        {
            EXPECT_EQ(EVP_DigestUpdate(
                          context.get(),
                          buffer.data(),
                          static_cast<std::size_t>(count)),
                      1);
        }
    }

    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digestLength = 0;
    EXPECT_EQ(EVP_DigestFinal_ex(context.get(), digest.data(), &digestLength), 1);

    constexpr char kHex[] = "0123456789abcdef";
    std::string hex;
    for (unsigned int index = 0; index < digestLength; ++index)
    {
        const auto byte = digest[index];
        hex.push_back(kHex[(byte >> 4) & 0x0F]);
        hex.push_back(kHex[byte & 0x0F]);
    }
    return hex;
}

[[nodiscard]] std::filesystem::path FixturePath(const char* fileName);
[[nodiscard]] std::filesystem::path RuntimeBridgeAssembly();

[[nodiscard]] inline VerifiedScriptFile VerifiedFile(const std::filesystem::path& path)
{
    return {path, "sha256:" + Sha256Hex(path)};
}

struct VerifiedGenerationFixture
{
    std::filesystem::path root;
    VerifiedScriptGenerationLoadRequest request;
};

[[nodiscard]] nlohmann::json VerifiedOperationCatalog(const VerifiedScriptGenerationLoadRequest& request);

[[nodiscard]] inline VerifiedGenerationFixture CreateVerifiedGeneration(const char* name)
{
    VerifiedGenerationFixture fixture;
    fixture.root = TempPackageRoot(name);
    const auto assembly = fixture.root / "fixture.scripts.dll";
    const auto runtimeConfig = fixture.root / "fixture.scripts.runtimeconfig.json";
    std::filesystem::copy_file(FixturePath("CSharpScriptHostFixture.scripts.dll"),
        assembly, std::filesystem::copy_options::overwrite_existing);
    std::filesystem::copy_file(
        FixturePath("CSharpScriptHostFixture.scripts.runtimeconfig.json"),
        runtimeConfig, std::filesystem::copy_options::overwrite_existing);

    auto& request = fixture.request;
    request.projectId = "project-fixture"; request.projectHash = "sha256:project";
    request.sourceRevision = "sha256:revision"; request.sourceSetHash = "sha256:sources";
    request.referenceManifestHash = "sha256:references";
    request.packageGraphHash = "sha256:packages";
    request.packageGenerationId = "generation-fixture"; request.packageGenerationHash = "sha256:generation-fixture";
    request.runtimeBridgeLogicalReferenceId = "runtime-bridge"; request.runtimeBridgeHash = "sha256:" + Sha256Hex(RuntimeBridgeAssembly());
    request.runtimeBridgeAbi = "NativeCallbackTable.v20+NamedAction.v1";
    request.targetFramework = "net10.0";
    request.runtimeCompatibility = "0.0.11";
    request.trust = "TrustedEngineDistribution";
    request.assembly = VerifiedFile(assembly);
    request.runtimeConfig = VerifiedFile(runtimeConfig);

    const auto identity = [&]
    {
        return nlohmann::json{{"schemaVersion", 1}, {"projectId", request.projectId},
            {"projectHash", request.projectHash},
            {"sourceRevision", request.sourceRevision},
            {"sourceSetHash", request.sourceSetHash}};
    }; auto assemblyManifest = identity();
    assemblyManifest.update({{"assemblyHash", request.assembly.byteHash},
        {"runtimeConfigHash", request.runtimeConfig.byteHash},
        {"referenceManifestHash", request.referenceManifestHash},
        {"runtimeBridgeLogicalReferenceId", request.runtimeBridgeLogicalReferenceId},
        {"runtimeBridgeHash", request.runtimeBridgeHash},
        {"targetFramework", request.targetFramework},
        {"runtimeCompatibility", request.runtimeCompatibility}, {"trust", request.trust}});
    auto behaviorManifest = identity();
    behaviorManifest["schemaVersion"] = 2;
    behaviorManifest["behaviors"] = nlohmann::json::array({
        {{"behaviorId", "Game.PlayerScript"}, {"capabilities", nlohmann::json::array({
            kTransformReadWriteCapability})}, {"actions", nlohmann::json::array({
                {{"actionId", "Interact"}, {"attributeTypeId",
                    "SagaEngine.Scripting.SagaActionAttribute"}, {"method", "OnStart"},
                    {"publiclyInvocable", true}}})}, {"stateAccesses", nlohmann::json::array()}}});
    auto actionManifest = identity();
    actionManifest["actions"] = nlohmann::json::array({
        {{"behaviorId", "Game.PlayerScript"}, {"actionId", "Interact"},
            {"attributeTypeId", "SagaEngine.Scripting.SagaActionAttribute"},
            {"method", "OnStart"}, {"publiclyInvocable", true}}});
    auto capabilityManifest = identity();
    capabilityManifest["packageGraphHash"] = request.packageGraphHash;
    capabilityManifest["capabilities"] = nlohmann::json::array({kTransformReadWriteCapability});
    const auto operationCatalog = VerifiedOperationCatalog(request);

    const auto writeManifest = [&](const char* fileName, const nlohmann::json& value)
    {
        const auto path = fixture.root / fileName;
        WriteFile(path, value.dump(2) + "\n");
        return VerifiedFile(path);
    };
    request.assemblyManifest = writeManifest("assembly_manifest_v1.json", assemblyManifest);
    request.behaviorManifest = writeManifest("behavior_manifest_v2.json", behaviorManifest);
    request.namedActionManifest = writeManifest("named_actions_v1.json", actionManifest);
    request.capabilityManifest = writeManifest("capabilities_v1.json", capabilityManifest);
    request.operationCatalog = writeManifest("saga_api_operations_v1.json", operationCatalog);
    return fixture;
}

inline void RewriteVerifiedJson(VerifiedScriptFile& file, const nlohmann::json& value)
{
    WriteFile(file.path, value.dump(2) + "\n");
    file.byteHash = "sha256:" + Sha256Hex(file.path);
}

[[nodiscard]] inline nlohmann::json ReadJson(const VerifiedScriptFile& file)
{
    std::ifstream input(file.path);
    return nlohmann::json::parse(input);
}

[[nodiscard]] inline ScriptPackageLoadRequest MakePackageRequest(
    const std::filesystem::path& root)
{
    ScriptPackageLoadRequest request;
    request.packageRoot = root;
    request.scriptArtifactManifest = "Manifests/script_artifacts.json";
    request.packageId = "csharp.fixture";
    return request;
}

[[nodiscard]] inline std::filesystem::path FixturePath(const char* fileName)
{
    return std::filesystem::path(SAGA_CSHARP_SCRIPT_FIXTURE_DIR) / fileName;
}

[[nodiscard]] inline std::filesystem::path RuntimeBridgeAssembly()
{
    return std::filesystem::path(SAGA_SCRIPT_RUNTIME_BRIDGE_ASSEMBLY);
}

[[nodiscard]] inline CSharpScriptHostOptions HostOptions(
    ISagaScriptWorld* world = nullptr,
    std::vector<ScriptLogEvent>* logEvents = nullptr)
{
    CSharpScriptHostOptions options;
    options.runtimeBridgeAssembly = RuntimeBridgeAssembly();
    options.dotnetRoot = std::filesystem::path(SAGA_DOTNET_ROOT);
    options.world = world;
    if (logEvents != nullptr)
    {
        options.logSink = [logEvents](const ScriptLogEvent& event)
        {
            logEvents->push_back(event);
        };
    }
    return options;
}

[[nodiscard]] inline std::string JsonStringArray(
    const std::vector<std::string>& values)
{
    std::ostringstream output;
    output << "[";
    for (std::size_t index = 0; index < values.size(); ++index)
    {
        if (index != 0)
        {
            output << ", ";
        }
        output << "\"" << values[index] << "\"";
    }
    output << "]";
    return output.str();
}

[[nodiscard]] inline std::filesystem::path CreateValidPackage(
    const char* name,
    const std::vector<std::string>& capabilities = {})
{
    const auto root = TempPackageRoot(name);
    const auto artifactDirectory = root / "Build" / "Artifacts" / "Scripts";
    std::filesystem::create_directories(artifactDirectory);

    const auto assemblyPath = artifactDirectory /
        "CSharpScriptHostFixture.scripts.dll";
    const auto runtimeConfigPath = artifactDirectory /
        "CSharpScriptHostFixture.scripts.runtimeconfig.json";
    std::filesystem::copy_file(
        FixturePath("CSharpScriptHostFixture.scripts.dll"),
        assemblyPath,
        std::filesystem::copy_options::overwrite_existing);
    std::filesystem::copy_file(
        FixturePath("CSharpScriptHostFixture.scripts.runtimeconfig.json"),
        runtimeConfigPath,
        std::filesystem::copy_options::overwrite_existing);
    std::filesystem::copy_file(
        RuntimeBridgeAssembly(),
        artifactDirectory / "SagaScript.RuntimeBridge.dll",
        std::filesystem::copy_options::overwrite_existing);

    const auto hash = "sha256:" + Sha256Hex(assemblyPath);
    const auto capabilityJson = JsonStringArray(capabilities);
    WriteFile(
        root / "Manifests" / "script_artifacts.json",
        "{\n"
        "  \"schemaVersion\": 1,\n"
        "  \"toolName\": \"sagascript\",\n"
        "  \"toolchainVersion\": \"0.0.8-dev\",\n"
        "  \"targetFramework\": \"net10.0\",\n"
        "  \"sourceHash\": \"sha256:test\",\n"
        "  \"artifacts\": [\n"
        "    {\n"
        "      \"artifactId\": \"artifact://scripts/game/player\",\n"
        "      \"scriptId\": \"script://game/player\",\n"
        "      \"assemblyPath\": \"Build/Artifacts/Scripts/CSharpScriptHostFixture.scripts.dll\",\n"
        "      \"runtimeConfigPath\": \"Build/Artifacts/Scripts/CSharpScriptHostFixture.scripts.runtimeconfig.json\",\n"
        "      \"hash\": \"" + hash + "\",\n"
        "      \"authority\": \"ServerOnly\",\n"
        "      \"packageDestinationIntent\": \"server\",\n"
        "      \"requestedCapabilities\": " + capabilityJson + ",\n"
        "      \"grantedCapabilities\": " + capabilityJson + ",\n"
        "      \"bindingIds\": [],\n"
        "      \"sourceFiles\": []\n"
        "    }\n"
        "  ],\n"
        "  \"diagnosticSummary\": {\n"
        "    \"errorCount\": 0,\n"
        "    \"warningCount\": 0,\n"
        "    \"hasBlockingDiagnostics\": false\n"
        "  }\n"
        "}\n");
    WriteFile(
        root / "Manifests" / "script_capabilities.json",
        "{\n"
        "  \"schemaVersion\": 1,\n"
        "  \"scripts\": [\n"
        "    {\n"
        "      \"scriptId\": \"script://game/player\",\n"
        "      \"authority\": \"ServerOnly\",\n"
        "      \"packageDestinationIntent\": \"server\",\n"
        "      \"requestedCapabilities\": " + capabilityJson + ",\n"
        "      \"grantedCapabilities\": " + capabilityJson + "\n"
        "    }\n"
        "  ],\n"
        "  \"diagnosticSummary\": {\n"
        "    \"errorCount\": 0,\n"
        "    \"warningCount\": 0,\n"
        "    \"hasBlockingDiagnostics\": false\n"
        "  }\n"
        "}\n");
    return root;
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

[[nodiscard]] inline ScriptInstanceCreateRequest MakeInstanceRequest(
    const SagaEngine::Scripting::ScriptPackageHandle package,
    const char* classId,
    const ScriptEntityHandle selfEntity = {})
{
    ScriptInstanceCreateRequest request;
    request.package = package;
    request.classId = ScriptClassId{classId};
    request.scriptId = "script://game/player";
    request.selfEntity = selfEntity;
    return request;
}

[[nodiscard]] inline UiNamedActionContext MakeUiHandlerContext()
{
    UiNamedActionContext context;
    context.actionId = UiActionId::FromString("connect_to_server");
    context.screenId = UiScreenId::FromString("connect_screen");
    context.elementId = UiElementId::FromString("connect_button");
    context.eventType = UiEventType::TextChanged;
    context.text = "local-dev";
    return context;
}

} // namespace CSharpScriptHostTestsSupport
