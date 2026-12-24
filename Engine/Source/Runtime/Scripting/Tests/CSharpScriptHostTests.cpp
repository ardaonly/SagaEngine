// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostTests.cpp
/// @brief Focused tests for the hostfxr-backed C# SagaScript host.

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

namespace
{

using SagaEngine::Scripting::CSharpScriptHost;
using SagaEngine::Scripting::CSharpScriptHostOptions;
using SagaEngine::Scripting::ISagaScriptWorld;
using SagaEngine::Scripting::ScriptClassId;
using SagaEngine::Scripting::ScriptColor;
using SagaEngine::Scripting::ScriptEntityColorResult;
using SagaEngine::Scripting::ScriptEntityCreateResult;
using SagaEngine::Scripting::ScriptEntityHandle;
using SagaEngine::Scripting::ScriptEntityPositionResult;
using SagaEngine::Scripting::ScriptEntityRotationResult;
using SagaEngine::Scripting::ScriptEntityVector3Result;
using SagaEngine::Scripting::ScriptHostOperationResult;
using SagaEngine::Scripting::ScriptHostDiagnostics::AssemblyLoadFailed;
using SagaEngine::Scripting::ScriptHostDiagnostics::ClassInvalid;
using SagaEngine::Scripting::ScriptHostDiagnostics::ClassMissing;
using SagaEngine::Scripting::ScriptHostDiagnostics::InvalidEntityHandle;
using SagaEngine::Scripting::ScriptHostDiagnostics::ManagedException;
using SagaEngine::Scripting::ScriptHostDiagnostics::RuntimeConfigInvalid;
using SagaEngine::Scripting::ScriptHostDiagnostics::RuntimeConfigMissing;
using SagaEngine::Scripting::ScriptHostDiagnostics::ScriptCapabilityDenied;
using SagaEngine::Scripting::ScriptHostDiagnostics::UiNamedActionInvalidSignature;
using SagaEngine::Scripting::ScriptHostDiagnostics::UiNamedActionMethodMissing;
using SagaEngine::Scripting::ScriptHostDiagnostics::UiNamedActionReturnedFalse;
using SagaEngine::Scripting::ScriptInstanceCreateRequest;
using SagaEngine::Scripting::ScriptInstanceHandle;
using SagaEngine::Scripting::ScriptLifecycleService;
using SagaEngine::Scripting::ScriptLogEvent;
using SagaEngine::Scripting::ScriptPackageLoadRequest;
using SagaEngine::Scripting::ScriptQuaternion;
using SagaEngine::Scripting::ScriptStateBoolResult;
using SagaEngine::Scripting::ScriptUiNamedActionContext;
using SagaEngine::Scripting::ScriptUiNamedActionEventType;
using SagaEngine::Scripting::ScriptUiNamedActionInvocation;
using SagaEngine::Scripting::ScriptVector3;
using SagaEngine::Scripting::VerifiedScriptFile;
using SagaEngine::Scripting::VerifiedScriptGenerationLoadRequest;
using SagaEngine::UI::CSharpUiNamedActionHandler;
using SagaEngine::UI::CSharpUiNamedActionHandlerOptions;
using SagaEngine::UI::UiActionId;
using SagaEngine::UI::UiDiagnosticSeverity;
using SagaEngine::UI::UiElementId;
using SagaEngine::UI::UiEventType;
using SagaEngine::UI::UiNamedActionContext;
using SagaEngine::UI::UiNamedActionHandlerDiagnosticCode;
using SagaEngine::UI::UiScreenId;

constexpr const char* kCreateEntityCapability = "Gameplay.World.CreateEntity";
constexpr const char* kTransformReadCapability = "Gameplay.Transform.Read";
constexpr const char* kTransformWriteCapability = "Gameplay.Transform.Write";
constexpr const char* kTransformReadWriteCapability = "World.Transform.ReadWrite";

[[nodiscard]] std::filesystem::path TempPackageRoot(const char* name)
{
    const auto root = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    return root;
}

void WriteFile(const std::filesystem::path& path, const std::string& contents)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path);
    output << contents;
}

[[nodiscard]] std::string Sha256Hex(const std::filesystem::path& path)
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

[[nodiscard]] VerifiedScriptFile VerifiedFile(const std::filesystem::path& path)
{
    return {path, "sha256:" + Sha256Hex(path)};
}

struct VerifiedGenerationFixture
{
    std::filesystem::path root;
    VerifiedScriptGenerationLoadRequest request;
};

[[nodiscard]] nlohmann::json VerifiedOperationCatalog(const VerifiedScriptGenerationLoadRequest& request);

[[nodiscard]] VerifiedGenerationFixture CreateVerifiedGeneration(const char* name)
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
    request.runtimeBridgeAbi = "NativeCallbackTable.v19+NamedAction.v1";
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

void RewriteVerifiedJson(VerifiedScriptFile& file, const nlohmann::json& value)
{
    WriteFile(file.path, value.dump(2) + "\n");
    file.byteHash = "sha256:" + Sha256Hex(file.path);
}

[[nodiscard]] nlohmann::json ReadJson(const VerifiedScriptFile& file)
{
    std::ifstream input(file.path);
    return nlohmann::json::parse(input);
}

[[nodiscard]] ScriptPackageLoadRequest MakePackageRequest(
    const std::filesystem::path& root)
{
    ScriptPackageLoadRequest request;
    request.packageRoot = root;
    request.scriptArtifactManifest = "Manifests/script_artifacts.json";
    request.packageId = "csharp.fixture";
    return request;
}

[[nodiscard]] std::filesystem::path FixturePath(const char* fileName)
{
    return std::filesystem::path(SAGA_CSHARP_SCRIPT_FIXTURE_DIR) / fileName;
}

[[nodiscard]] std::filesystem::path RuntimeBridgeAssembly()
{
    return std::filesystem::path(SAGA_SCRIPT_RUNTIME_BRIDGE_ASSEMBLY);
}

[[nodiscard]] CSharpScriptHostOptions HostOptions(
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

void SetEnvironment(const char* name, const std::filesystem::path& value)
{
#if defined(_WIN32)
    _putenv_s(name, value.string().c_str());
#else
    setenv(name, value.string().c_str(), 1);
#endif
}

[[nodiscard]] std::string JsonStringArray(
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

[[nodiscard]] std::filesystem::path CreateValidPackage(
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

[[nodiscard]] std::vector<std::string> ReadLines(const std::filesystem::path& path)
{
    std::ifstream input(path);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(input, line))
    {
        lines.push_back(line);
    }
    return lines;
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

[[nodiscard]] SagaEngine::Scripting::ScriptDiagnostic MakeTestDiagnostic(
    std::string code,
    std::string message)
{
    SagaEngine::Scripting::ScriptDiagnostic diagnostic;
    diagnostic.diagnostic.code.value = std::move(code);
    diagnostic.diagnostic.message = std::move(message);
    return diagnostic;
}

class TestScriptWorld final : public ISagaScriptWorld
{
public:
    ScriptEntityCreateResult CreateEntity(const std::string& name) override
    {
        const auto handle = nextEntityHandle_++;
        entities_.emplace(
            handle,
            EntityState{name, ScriptVector3{}});
        lastCreatedEntity_.value = handle;

        ScriptEntityCreateResult result;
        result.succeeded = true;
        result.entity.value = handle;
        return result;
    }

    ScriptHostOperationResult SetPosition(
        const ScriptEntityHandle entity,
        const ScriptVector3 position) override
    {
        ScriptHostOperationResult result;
        const auto iterator = entities_.find(entity.value);
        if (iterator == entities_.end())
        {
            result.diagnostics.push_back(MakeTestDiagnostic(
                InvalidEntityHandle,
                "Test script world received an invalid entity handle."));
            result.diagnostics.back().metadata["entityHandle"] =
                std::to_string(entity.value);
            return result;
        }

        iterator->second.position = position;
        result.succeeded = true;
        return result;
    }

    ScriptEntityPositionResult GetPosition(
        const ScriptEntityHandle entity) const override
    {
        ScriptEntityPositionResult result;
        const auto iterator = entities_.find(entity.value);
        if (iterator == entities_.end())
        {
            result.diagnostics.push_back(MakeTestDiagnostic(
                InvalidEntityHandle,
                "Test script world received an invalid entity handle."));
            result.diagnostics.back().metadata["entityHandle"] =
                std::to_string(entity.value);
            return result;
        }

        result.succeeded = true;
        result.position = iterator->second.position;
        return result;
    }

    [[nodiscard]] std::size_t EntityCount() const noexcept
    {
        return entities_.size();
    }

    [[nodiscard]] ScriptVector3 Position(
        const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).position;
    }

    [[nodiscard]] ScriptEntityHandle LastCreatedEntity() const noexcept
    {
        return lastCreatedEntity_;
    }

    ScriptHostOperationResult SetRotation(const ScriptEntityHandle entity,
                                          const ScriptQuaternion rotation) override
    {
        return Modify(entity, [&](EntityState& state) { state.rotation = rotation; });
    }

    ScriptEntityRotationResult GetRotation(const ScriptEntityHandle entity) const override
    {
        ScriptEntityRotationResult result;
        if (const auto* state = Find(entity))
        {
            result.rotation = state->rotation;
            result.succeeded = true;
        }
        return result;
    }

    ScriptHostOperationResult SetScale(const ScriptEntityHandle entity,
                                       const ScriptVector3 scale) override
    {
        return Modify(entity, [&](EntityState& state) { state.scale = scale; });
    }

    ScriptEntityVector3Result GetScale(const ScriptEntityHandle entity) const override
    {
        ScriptEntityVector3Result result;
        if (const auto* state = Find(entity))
        {
            result.value = state->scale;
            result.succeeded = true;
        }
        return result;
    }

    ScriptHostOperationResult SetVisible(const ScriptEntityHandle entity,
                                         const bool visible) override
    {
        return Modify(entity, [&](EntityState& state) { state.visible = visible; });
    }

    ScriptStateBoolResult GetVisible(const ScriptEntityHandle entity) const override
    {
        ScriptStateBoolResult result;
        if (const auto* state = Find(entity))
        {
            result.value = state->visible;
            result.succeeded = true;
        }
        return result;
    }

    ScriptHostOperationResult SetColor(const ScriptEntityHandle entity,
                                       const ScriptColor color) override
    {
        return Modify(entity, [&](EntityState& state) { state.color = color; });
    }

    ScriptEntityColorResult GetColor(const ScriptEntityHandle entity) const override
    {
        ScriptEntityColorResult result;
        if (const auto* state = Find(entity))
        {
            result.color = state->color;
            result.succeeded = true;
        }
        return result;
    }

    ScriptHostOperationResult DestroyEntity(const ScriptEntityHandle entity) override
    {
        ScriptHostOperationResult result;
        result.succeeded = entities_.erase(entity.value) == 1;
        return result;
    }

    [[nodiscard]] bool Contains(const ScriptEntityHandle entity) const
    {
        return entities_.contains(entity.value);
    }

    [[nodiscard]] bool Exists(const ScriptEntityHandle entity) const override
    {
        return Contains(entity);
    }

    [[nodiscard]] ScriptQuaternion Rotation(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).rotation;
    }

    [[nodiscard]] ScriptVector3 Scale(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).scale;
    }

    [[nodiscard]] bool Visible(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).visible;
    }

    [[nodiscard]] ScriptColor Color(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).color;
    }

    ScriptEntityCreateResult FindEntity(const std::string& name) const override
    {
        ScriptEntityCreateResult result;
        for (const auto& [handle, state] : entities_)
        {
            if (state.name != name) continue;
            result.entity.value = handle;
            result.succeeded = true;
        }
        return result;
    }

    // Physics: every entity is a body; a wall at x = wall stops rays along +X.
    ScriptHostOperationResult SetPhysicsVector(const ScriptEntityHandle entity,
        const SagaEngine::Scripting::ScriptPhysicsVector which,
        const ScriptVector3 value) override
    {
        return Modify(entity, [&](EntityState& state)
        { (which == SagaEngine::Scripting::ScriptPhysicsVector::Velocity
               ? state.velocity : state.angularVelocity) = value; });
    }

    ScriptEntityVector3Result GetPhysicsVector(const ScriptEntityHandle entity,
        const SagaEngine::Scripting::ScriptPhysicsVector which) const override
    {
        ScriptEntityVector3Result result;
        if (const auto* state = Find(entity))
        {
            result.value = which == SagaEngine::Scripting::ScriptPhysicsVector::Velocity
                ? state->velocity : state->angularVelocity;
            result.succeeded = true;
        }
        return result;
    }

    ScriptHostOperationResult ApplyForce(const ScriptEntityHandle entity,
        const SagaEngine::Scripting::ScriptForceMode mode,
        const ScriptVector3 value) override
    {
        return Modify(entity, [&](EntityState& state)
        { state.pushes.emplace_back(mode, value); });
    }

    SagaEngine::Scripting::ScriptRaycastResult Raycast(const ScriptVector3 origin,
        const ScriptVector3 direction, const float maxDistance,
        const ScriptEntityHandle ignore) const override
    {
        SagaEngine::Scripting::ScriptRaycastResult result;
        result.succeeded = true;
        rayIgnores_.push_back(ignore.value);
        for (const auto& [handle, state] : entities_)
        {
            if (handle == ignore.value || state.name != "wall" || direction.x <= 0.0F) continue;
            const float distance = (state.position.x - origin.x) / direction.x;
            if (distance < 0.0F || distance > maxDistance) continue;
            result.hit = true;
            result.entity.value = handle;
            result.point = ScriptVector3{state.position.x, origin.y, origin.z};
            result.normal = ScriptVector3{-1.0F, 0.0F, 0.0F};
            result.distance = distance;
        }
        return result;
    }

    // Lights: only entities named "lamp" carry one.
    ScriptHostOperationResult SetLight(const ScriptEntityHandle entity,
        const SagaEngine::Scripting::ScriptLight& light) override
    {
        const auto* state = Find(entity);
        if (state == nullptr || state->name != "lamp") return {};
        return Modify(entity, [&](EntityState& changed) { changed.light = light; });
    }

    SagaEngine::Scripting::ScriptLightResult GetLight(const ScriptEntityHandle entity) const override
    {
        SagaEngine::Scripting::ScriptLightResult result;
        if (const auto* state = Find(entity); state != nullptr && state->name == "lamp")
        {
            result.light = state->light;
            result.succeeded = true;
        }
        return result;
    }

    [[nodiscard]] ScriptVector3 Velocity(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).velocity;
    }

    [[nodiscard]] ScriptVector3 AngularVelocity(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).angularVelocity;
    }

    [[nodiscard]] const std::vector<std::pair<SagaEngine::Scripting::ScriptForceMode, ScriptVector3>>&
    Pushes(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).pushes;
    }

    [[nodiscard]] SagaEngine::Scripting::ScriptLight Light(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).light;
    }

    [[nodiscard]] const std::vector<std::uint64_t>& RayIgnores() const noexcept { return rayIgnores_; }

private:
    struct EntityState
    {
        std::string name;
        ScriptVector3 position;
        ScriptQuaternion rotation;
        ScriptVector3 scale{1.0F, 1.0F, 1.0F};
        bool visible = true;
        ScriptColor color;
        ScriptVector3 velocity;
        ScriptVector3 angularVelocity;
        std::vector<std::pair<SagaEngine::Scripting::ScriptForceMode, ScriptVector3>> pushes;
        SagaEngine::Scripting::ScriptLight light{ScriptColor{}, 1.0F, 8.0F, 30.0F, 45.0F};
    };

    [[nodiscard]] const EntityState* Find(const ScriptEntityHandle entity) const
    {
        const auto iterator = entities_.find(entity.value);
        return iterator == entities_.end() ? nullptr : &iterator->second;
    }

    template <typename Change>
    ScriptHostOperationResult Modify(const ScriptEntityHandle entity, Change&& change)
    {
        ScriptHostOperationResult result;
        const auto iterator = entities_.find(entity.value);
        if (iterator == entities_.end()) return result;
        change(iterator->second);
        result.succeeded = true;
        return result;
    }

    std::uint64_t nextEntityHandle_ = 1;
    ScriptEntityHandle lastCreatedEntity_;
    std::unordered_map<std::uint64_t, EntityState> entities_;
    mutable std::vector<std::uint64_t> rayIgnores_;
};

[[nodiscard]] ScriptInstanceCreateRequest MakeInstanceRequest(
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

[[nodiscard]] ScriptUiNamedActionInvocation MakeUiActionInvocation(
    const ScriptInstanceHandle instance,
    std::string methodName)
{
    ScriptUiNamedActionInvocation invocation;
    invocation.instance = instance;
    invocation.methodName = std::move(methodName);
    invocation.context.actionId = "connect_to_server";
    invocation.context.screenId = "connect_screen";
    invocation.context.elementId = "connect_button";
    invocation.context.eventType = ScriptUiNamedActionEventType::TextChanged;
    invocation.context.text = "local-dev";
    return invocation;
}

[[nodiscard]] UiNamedActionContext MakeUiHandlerContext()
{
    UiNamedActionContext context;
    context.actionId = UiActionId::FromString("connect_to_server");
    context.screenId = UiScreenId::FromString("connect_screen");
    context.elementId = UiElementId::FromString("connect_button");
    context.eventType = UiEventType::TextChanged;
    context.text = "local-dev";
    return context;
}

} // namespace
#include "CSharpScriptHostIdentityTests.hpp"
#include "CSharpScriptHostSemanticOperationTests.hpp"
#include "CSharpScriptHostPerformanceTests.hpp"
#include "CSharpScriptHostHighLevelTests.hpp"
#include "CSharpScriptHostLowLevelTests.hpp"
#include "CSharpScriptHostTwoDepthsTests.hpp"
#include "CSharpScriptHostPhysicsTests.hpp"

TEST(CSharpScriptHostTests, MinimalManagedScriptLoadsAndRunsLifecycle)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_valid_package");
    const auto& logPath = ManagedLifecycleLogPath();
    std::filesystem::remove(logPath);

    CSharpScriptHost host(HostOptions());
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded());

    const auto instance = service.CreateInstance(
        loadResult.package,
        ScriptClassId{"Game.PlayerScript"});
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);
    EXPECT_EQ(host.InstanceCount(), 1U);

    EXPECT_TRUE(service.StartInstance(instance.instance).Succeeded());
    EXPECT_TRUE(service.UpdateInstance(instance.instance, 0.25).Succeeded());
    EXPECT_TRUE(service.DestroyInstance(instance.instance).Succeeded());
    EXPECT_EQ(host.InstanceCount(), 0U);

    const auto lines = ReadLines(logPath);
    ASSERT_EQ(lines.size(), 4u);
    EXPECT_EQ(lines[0], "OnCreate");
    EXPECT_EQ(lines[1], "OnStart");
    EXPECT_EQ(lines[2], "OnUpdate:0.25");
    EXPECT_EQ(lines[3], "OnDestroy");
}

TEST(CSharpScriptHostTests, ScriptContextIsAvailableDuringLifecycle)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_context_lifecycle");
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(nullptr, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.ContextProbeScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    EXPECT_TRUE(service.StartInstance(instance.instance).Succeeded());
    EXPECT_TRUE(service.UpdateInstance(instance.instance, 0.25).Succeeded());
    EXPECT_TRUE(service.DestroyInstance(instance.instance).Succeeded());

    ASSERT_EQ(logs.size(), 4u);
    EXPECT_EQ(logs[0].message, "Context:OnCreate:True");
    EXPECT_EQ(logs[1].message, "Context:OnStart:True");
    EXPECT_EQ(logs[2].message, "Context:OnUpdate:True:0.25");
    EXPECT_EQ(logs[3].message, "Context:OnDestroy:True");
}
TEST(CSharpScriptHostTests, ScriptContextLogInfoIsObservedByNativeHost)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_context_log");
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(nullptr, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.ContextLogScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    EXPECT_TRUE(service.StartInstance(instance.instance).Succeeded());

    ASSERT_EQ(logs.size(), 1u);
    EXPECT_EQ(logs[0].scriptId, "script://game/player");
    EXPECT_EQ(logs[0].message, "ContextLog:OnStart");
}

TEST(CSharpScriptHostTests, ScriptContextWorldCreatesEntityAndSetsPosition)
{
    const auto packageRoot = CreateValidPackage(
        "saga_csharp_host_context_world",
        {kCreateEntityCapability, kTransformReadCapability, kTransformWriteCapability});
    TestScriptWorld world;
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(&world, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.WorldMutationScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    EXPECT_TRUE(service.StartInstance(instance.instance).Succeeded());

    ASSERT_EQ(world.EntityCount(), 1u);
    const auto position = world.Position(world.LastCreatedEntity());
    EXPECT_FLOAT_EQ(position.x, 1.0F);
    EXPECT_FLOAT_EQ(position.y, 2.0F);
    EXPECT_FLOAT_EQ(position.z, 3.0F);
    ASSERT_FALSE(logs.empty());
    EXPECT_EQ(logs.back().message, "WorldMutation:Start:1");
}

TEST(CSharpScriptHostTests, ScriptContextOnUpdateMutatesPositionUsingDeltaTime)
{
    const auto packageRoot = CreateValidPackage(
        "saga_csharp_host_context_update_position",
        {kCreateEntityCapability, kTransformReadCapability, kTransformWriteCapability});
    TestScriptWorld world;
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(&world, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.WorldMutationScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    ASSERT_TRUE(service.StartInstance(instance.instance).Succeeded());
    EXPECT_TRUE(service.UpdateInstance(instance.instance, 0.25).Succeeded());

    const auto position = world.Position(world.LastCreatedEntity());
    EXPECT_FLOAT_EQ(position.x, 1.25F);
    EXPECT_FLOAT_EQ(position.y, 2.0F);
    EXPECT_FLOAT_EQ(position.z, 3.0F);
    ASSERT_FALSE(logs.empty());
    EXPECT_EQ(logs.back().message, "WorldMutation:Update:0.25");
}

TEST(CSharpScriptHostTests, ScriptContextSelfEntityCanMutatePosition)
{
    const auto packageRoot = CreateValidPackage(
        "saga_csharp_host_context_self",
        {kTransformReadCapability, kTransformWriteCapability});
    TestScriptWorld world;
    const auto self = world.CreateEntity("self").entity;
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(&world, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.SelfMutationScript",
        self));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    ASSERT_TRUE(service.StartInstance(instance.instance).Succeeded());
    EXPECT_TRUE(service.UpdateInstance(instance.instance, 0.5).Succeeded());

    const auto position = world.Position(self);
    EXPECT_FLOAT_EQ(position.x, 4.5F);
    EXPECT_FLOAT_EQ(position.y, 5.0F);
    EXPECT_FLOAT_EQ(position.z, 6.0F);
}

TEST(CSharpScriptHostTests, ReplayPresentsOnlyOnTheGhostAndRestoresItsOriginalState)
{
    const auto root = CreateValidPackage("saga_script_replay",
        {kTransformReadWriteCapability, "Gameplay.World.FindEntity", "World.Appearance.ReadWrite"});
    TestScriptWorld world;
    const auto self = world.CreateEntity("Runner").entity;
    const auto ghost = world.CreateEntity("Ghost").entity;
    ASSERT_TRUE(world.SetPosition(ghost, {-10, 0, 0}).Succeeded());
    ASSERT_TRUE(world.SetVisible(ghost, false).Succeeded());
    CSharpScriptHost host(HostOptions(&world));
    ScriptLifecycleService service(host);
    const auto package = service.LoadPackage(MakePackageRequest(root));
    ASSERT_TRUE(package.Succeeded()) << DescribeDiagnostics(package.diagnostics);
    const auto script = service.CreateInstance(MakeInstanceRequest(package.package, "Game.ReplayProbe", self));
    ASSERT_TRUE(script.Succeeded()) << DescribeDiagnostics(script.diagnostics);
    const auto start = service.StartInstance(script.instance);
    ASSERT_TRUE(start.Succeeded()) << DescribeDiagnostics(start.diagnostics);
    const float expected[] = {-10, 0, 4, 4, 8, -10};
    for (int frame = 0; frame < 6; ++frame)
    {
        const auto step = service.UpdateInstance(script.instance, frame == 0 ? 0.5 : 0.25);
        ASSERT_TRUE(step.Succeeded()) << frame << DescribeDiagnostics(step.diagnostics);
        EXPECT_FLOAT_EQ(world.Position(self).x, 8.f);
        EXPECT_FLOAT_EQ(world.Position(ghost).x, expected[frame]) << frame;
        EXPECT_EQ(world.Visible(ghost), frame != 0 && frame != 5);
        if (frame == 2)
        {
            EXPECT_FLOAT_EQ(world.Scale(ghost).x, 2.f);
            EXPECT_NEAR(std::abs(world.GetRotation(ghost).rotation.y), 0.3826834f, 1.e-4f);
        }
    }
    EXPECT_FLOAT_EQ(world.Scale(ghost).x, 1.f);
}

TEST(CSharpScriptHostTests, DestroyingReplayBehaviorRestoresTheGhost)
{
    const auto root = CreateValidPackage("saga_script_replay_destroy",
        {kTransformReadWriteCapability, "Gameplay.World.FindEntity", "World.Appearance.ReadWrite"});
    TestScriptWorld world;
    const auto self = world.CreateEntity("Runner").entity;
    const auto ghost = world.CreateEntity("Ghost").entity;
    ASSERT_TRUE(world.SetPosition(ghost, {19, 0, 0}).Succeeded());
    CSharpScriptHost host(HostOptions(&world));
    ScriptLifecycleService service(host);
    const auto package = service.LoadPackage(MakePackageRequest(root));
    ASSERT_TRUE(package.Succeeded());
    const auto script = service.CreateInstance(MakeInstanceRequest(package.package, "Game.ReplayProbe", self));
    ASSERT_TRUE(script.Succeeded());
    ASSERT_TRUE(service.StartInstance(script.instance).Succeeded());
    ASSERT_TRUE(service.UpdateInstance(script.instance, 0.5).Succeeded());
    ASSERT_TRUE(service.UpdateInstance(script.instance, 0.25).Succeeded());
    EXPECT_FLOAT_EQ(world.Position(ghost).x, 0.f);
    ASSERT_TRUE(service.DestroyInstance(script.instance).Succeeded());
    EXPECT_FLOAT_EQ(world.Position(ghost).x, 19.f);
}

TEST(CSharpScriptHostTests, InvalidScriptEntityHandleProducesDiagnostic)
{
    const auto packageRoot = CreateValidPackage(
        "saga_csharp_host_context_invalid_self",
        {kTransformWriteCapability});
    TestScriptWorld world;
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(&world, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.InvalidSelfScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    const auto result = service.StartInstance(instance.instance);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u) << DescribeDiagnostics(result.diagnostics);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, InvalidEntityHandle);
    ASSERT_FALSE(logs.empty());
    EXPECT_EQ(logs.back().message, "InvalidSelf:SetPosition:False");
}

TEST(CSharpScriptHostTests, MissingCapabilityBlocksWorldCreateEntity)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_context_missing_capability");
    TestScriptWorld world;
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(&world, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.MissingCapabilityScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    const auto result = service.StartInstance(instance.instance);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u) << DescribeDiagnostics(result.diagnostics);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, ScriptCapabilityDenied);
    EXPECT_EQ(
        result.diagnostics[0].metadata.at("capability"),
        kCreateEntityCapability);
    EXPECT_EQ(world.EntityCount(), 0u);
    ASSERT_FALSE(logs.empty());
    EXPECT_EQ(logs.back().message, "MissingCapability:CreateEntity:False");
}

TEST(CSharpScriptHostTests, UiNamedActionPublishesTypedScreenValuesThroughState)
{
    const auto package = CreateValidPackage("saga_screen_state", {"Gameplay.State.ReadWrite"});
    PerformanceStatePort state;
    auto options = HostOptions();
    options.statePort = &state;
    CSharpScriptHost host(std::move(options));
    ScriptLifecycleService service(host);
    const auto load = service.LoadPackage(MakePackageRequest(package));
    ASSERT_TRUE(load.Succeeded()) << DescribeDiagnostics(load.diagnostics);
    const auto instance = service.CreateInstance(
        MakeInstanceRequest(load.package, "Game.UiNamedActionScript", ScriptEntityHandle{7}));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);
    CSharpUiNamedActionHandler handler({host, instance.instance, "PublishHud"});
    const auto result = handler.Invoke(MakeUiHandlerContext());
    ASSERT_TRUE(result.Succeeded()) << result.message;
    EXPECT_TRUE(state.GetBool("hud.ready").value);
    EXPECT_EQ(state.GetInt32("hud.score").value, 42);
    EXPECT_DOUBLE_EQ(state.GetDouble("hud.time").value, 1.5);
    EXPECT_DOUBLE_EQ(state.GetDouble("hud.energy").value, 0.25);
}

TEST(CSharpScriptHostTests, UiNamedActionInvokesManagedMethodAndPreservesContext)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_ui_named_action");
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(nullptr, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.UiNamedActionScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    CSharpUiNamedActionHandler handler(CSharpUiNamedActionHandlerOptions{
        host,
        instance.instance,
        "RecordUiAction",
    });
    const auto result = handler.Invoke(MakeUiHandlerContext());

    EXPECT_TRUE(result.Succeeded());
    EXPECT_EQ(result.code, UiNamedActionHandlerDiagnosticCode::None);
    ASSERT_EQ(logs.size(), 1u);
    EXPECT_EQ(
        logs[0].message,
        "UiAction:connect_to_server:connect_screen:connect_button:"
        "TextChanged:local-dev");
}

TEST(CSharpScriptHostTests, UiNamedActionBoolReturnTrueSucceeds)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_ui_named_action_bool");
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(nullptr, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.UiNamedActionScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    CSharpUiNamedActionHandler handler(CSharpUiNamedActionHandlerOptions{
        host,
        instance.instance,
        "BoolUiAction",
    });
    const auto result = handler.Invoke(MakeUiHandlerContext());

    EXPECT_TRUE(result.Succeeded());
    ASSERT_EQ(logs.size(), 1u);
    EXPECT_EQ(logs[0].message, "UiBool:connect_to_server:local-dev");
}

TEST(CSharpScriptHostTests, MissingUiNamedActionMethodIsDeterministic)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_ui_named_action_missing");
    CSharpScriptHost host(HostOptions());
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.UiNamedActionScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    const auto result = host.InvokeUiNamedAction(
        MakeUiActionInvocation(instance.instance, "MissingUiAction"));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        UiNamedActionMethodMissing);
    EXPECT_EQ(result.diagnostics[0].metadata.at("methodName"), "MissingUiAction");
}

TEST(CSharpScriptHostTests, InvalidUiNamedActionSignatureIsDeterministic)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_ui_named_action_invalid_signature");
    CSharpScriptHost host(HostOptions());
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.UiNamedActionScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    const auto result = host.InvokeUiNamedAction(
        MakeUiActionInvocation(instance.instance, "InvalidUiAction"));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        UiNamedActionInvalidSignature);
}

TEST(CSharpScriptHostTests, FalseUiNamedActionReturnBecomesHandlerFailure)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_ui_named_action_false");
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(nullptr, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.UiNamedActionScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    const auto scriptResult = host.InvokeUiNamedAction(
        MakeUiActionInvocation(instance.instance, "RejectUiAction"));
    ASSERT_FALSE(scriptResult.Succeeded());
    ASSERT_EQ(scriptResult.diagnostics.size(), 1u);
    EXPECT_EQ(
        scriptResult.diagnostics[0].diagnostic.code.value,
        UiNamedActionReturnedFalse);

    CSharpUiNamedActionHandler handler(CSharpUiNamedActionHandlerOptions{
        host,
        instance.instance,
        "RejectUiAction",
    });
    const auto handlerResult = handler.Invoke(MakeUiHandlerContext());

    EXPECT_FALSE(handlerResult.Succeeded());
    EXPECT_EQ(
        handlerResult.code,
        UiNamedActionHandlerDiagnosticCode::HandlerFailed);
    EXPECT_EQ(handlerResult.severity, UiDiagnosticSeverity::Error);
    ASSERT_GE(logs.size(), 2u);
    EXPECT_EQ(logs[0].message, "UiReject:connect_to_server");
}

TEST(CSharpScriptHostTests, ManagedUiNamedActionExceptionIsDeterministic)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_ui_named_action_exception");
    CSharpScriptHost host(HostOptions());
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.UiNamedActionScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    const auto result = host.InvokeUiNamedAction(
        MakeUiActionInvocation(instance.instance, "ThrowUiAction"));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, ManagedException);
    EXPECT_EQ(result.diagnostics[0].metadata.at("methodName"), "ThrowUiAction");
}

TEST(CSharpScriptHostTests, MissingManagedClassIsDeterministic)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_missing_class");
    CSharpScriptHost host(HostOptions());
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);

    const auto instance = service.CreateInstance(
        loadResult.package,
        ScriptClassId{"Game.MissingScript"});

    ASSERT_FALSE(instance.Succeeded());
    ASSERT_EQ(instance.diagnostics.size(), 1u);
    EXPECT_EQ(instance.diagnostics[0].diagnostic.code.value, ClassMissing);
}

TEST(CSharpScriptHostTests, ClassNotDerivingFromSagaScriptIsInvalid)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_invalid_class");
    CSharpScriptHost host(HostOptions());
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);

    const auto instance = service.CreateInstance(
        loadResult.package,
        ScriptClassId{"Game.NotASagaScript"});

    ASSERT_FALSE(instance.Succeeded());
    ASSERT_EQ(instance.diagnostics.size(), 1u);
    EXPECT_EQ(instance.diagnostics[0].diagnostic.code.value, ClassInvalid);
}

TEST(CSharpScriptHostTests, ManagedLifecycleExceptionIsDeterministic)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_lifecycle_exception");
    CSharpScriptHost host(HostOptions());
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(
        loadResult.package,
        ScriptClassId{"Game.ThrowingScript"});
    ASSERT_TRUE(instance.Succeeded());

    const auto result = service.StartInstance(instance.instance);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, ManagedException);
    EXPECT_EQ(result.diagnostics[0].metadata.at("lifecycleMethod"), "OnStart");
}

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
