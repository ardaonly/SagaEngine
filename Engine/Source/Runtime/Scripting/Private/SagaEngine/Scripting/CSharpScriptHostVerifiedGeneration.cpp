// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostVerifiedGeneration.cpp

#include <algorithm>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <tuple>

#include "CSharpScriptHostImpl.hpp"

namespace SagaEngine::Scripting
{

[[nodiscard]] ScriptPackageLoadResult CSharpScriptHost::Impl::LoadVerifiedGeneration(
    const VerifiedScriptGenerationLoadRequest& request)
{
    ScriptPackageLoadResult result;
    auto fail = [&](std::string code,
                    std::string message,
                    const std::filesystem::path& path = std::filesystem::path{}) {
        auto diagnostic = MakeDiagnostic(std::move(code),
                                         "Verified SagaScript generation rejected",
                                         std::move(message));
        if (!path.empty())
            diagnostic.metadata["path"] = path.generic_string();
        result.diagnostics.push_back(std::move(diagnostic));
    };
    const std::array<const VerifiedScriptFile*, 7> files{{&request.assembly,
                                                          &request.runtimeConfig,
                                                          &request.assemblyManifest,
                                                          &request.behaviorManifest,
                                                          &request.namedActionManifest,
                                                          &request.capabilityManifest,
                                                          &request.operationCatalog}};
    const bool compiledAhead = !options.nativeScriptLibrary.empty();
    for (const auto* file : files)
    {
        // A published game ships the native library in place of the
        // assembly and its runtime config: only their recorded hashes remain.
        if (compiledAhead && (file == &request.assembly || file == &request.runtimeConfig))
            continue;
        if (file->path.empty() || file->byteHash.empty() ||
            Sha256File(file->path) != file->byteHash)
        {
            fail(ScriptHostDiagnostics::ArtifactHashMismatch,
                 "A selected SagaScript artifact does not match its canonical byte hash.",
                 file->path);
            return result;
        }
    }
    if (!compiledAhead && (options.runtimeBridgeAssembly.empty() ||
        Sha256File(options.runtimeBridgeAssembly) != request.runtimeBridgeHash))
    {
        fail(ScriptHostDiagnostics::ArtifactHashMismatch,
             "The loaded RuntimeBridge binary does not match the verified generation.",
             options.runtimeBridgeAssembly);
        return result;
    }
    auto readJson = [&](const VerifiedScriptFile& file, nlohmann::json& value,
                        const int schemaVersion) -> bool {
        std::ifstream input(file.path, std::ios::binary);
        try
        {
            if (input)
                input >> value;
            return value.is_object() &&
                (schemaVersion < 0 ||
                 value.value("schemaVersion", -1) == schemaVersion);
        }
        catch (const nlohmann::json::exception&)
        {
            return false;
        }
    };
    nlohmann::json assembly, behaviors, actions, capabilities, operationCatalog;
    if (!readJson(request.assemblyManifest, assembly, 1) ||
        !readJson(request.behaviorManifest, behaviors, -1) ||
        (behaviors.value("schemaVersion", -1) != 2 &&
         behaviors.value("schemaVersion", -1) != 3 &&
         behaviors.value("schemaVersion", -1) != 4) ||
        !readJson(request.namedActionManifest, actions, 1) ||
        !readJson(request.capabilityManifest, capabilities, 1) ||
        !readJson(request.operationCatalog, operationCatalog, 1))
    {
        fail(ScriptHostDiagnostics::ManifestInvalid,
             "Verified generation requires behavior manifest schema version 2, 3, or 4 and schema "
             "version 1 assembly, named-action, and capability manifests.");
        return result;
    }
    const bool behaviorSchemaV3 = behaviors.value("schemaVersion", -1) >= 3;
    const bool behaviorSchemaV4 = behaviors.value("schemaVersion", -1) == 4;
    PackageState packageState;
    try
    {
        auto identityMatches = [&](const nlohmann::json& manifest) {
            return manifest.value("projectId", std::string{}) == request.projectId &&
                   manifest.value("projectHash", std::string{}) == request.projectHash &&
                   manifest.value("sourceRevision", std::string{}) == request.sourceRevision &&
                   manifest.value("sourceSetHash", std::string{}) == request.sourceSetHash;
        };
        if (!identityMatches(behaviors))
        {
            fail(ScriptHostDiagnostics::BehaviorManifestMismatch,
                 "Behavior manifest identity differs from the selected SagaScript generation.");
            return result;
        }
        if (!identityMatches(actions))
        {
            fail(ScriptHostDiagnostics::NamedActionManifestMismatch,
                 "Named-action manifest identity differs from the selected SagaScript generation.");
            return result;
        }
        if (!identityMatches(capabilities))
        {
            fail(ScriptHostDiagnostics::CapabilityManifestMismatch,
                 "Capability manifest identity differs from the selected SagaScript generation.");
            return result;
        }
        if (operationCatalog.value("projectId", std::string{}) != request.projectId ||
            operationCatalog.value("packageGenerationId", std::string{}) !=
                request.packageGenerationId ||
            operationCatalog.value("packageGenerationHash", std::string{}) !=
                request.packageGenerationHash ||
            operationCatalog.value("packageGraphHash", std::string{}) != request.packageGraphHash ||
            !operationCatalog.contains("operations") ||
            !operationCatalog["operations"].is_array())
        {
            fail(ScriptHostDiagnostics::ManifestInvalid,
                 "Semantic operation catalog identity differs from the verified generation.");
            return result;
        }
        if (!identityMatches(assembly) ||
            assembly.value("assemblyHash", std::string{}) != request.assembly.byteHash ||
            assembly.value("runtimeConfigHash", std::string{}) != request.runtimeConfig.byteHash ||
            assembly.value("referenceManifestHash", std::string{}) !=
                request.referenceManifestHash ||
            capabilities.value("packageGraphHash", std::string{}) != request.packageGraphHash)
        {
            fail(ScriptHostDiagnostics::ReferenceIdentityMismatch,
                 "Assembly, source, reference, or package graph identity is inconsistent.");
            return result;
        }
        if (assembly.value("runtimeBridgeLogicalReferenceId", std::string{}) !=
                request.runtimeBridgeLogicalReferenceId ||
            assembly.value("runtimeBridgeHash", std::string{}) != request.runtimeBridgeHash ||
            assembly.value("targetFramework", std::string{}) != request.targetFramework ||
            assembly.value("runtimeCompatibility", std::string{}) != request.runtimeCompatibility ||
            assembly.value("trust", std::string{}) != request.trust ||
            request.runtimeBridgeAbi != "NativeCallbackTable.v11+NamedAction.v1")
        {
            fail(ScriptHostDiagnostics::RuntimeBridgeMismatch,
                 "RuntimeBridge identity, ABI, framework, runtime, or trust is inconsistent.");
            return result;
        }
        if (!behaviors.contains("behaviors") || !behaviors["behaviors"].is_array() ||
            !actions.contains("actions") || !actions["actions"].is_array() ||
            !capabilities.contains("capabilities") || !capabilities["capabilities"].is_array())
        {
            fail(ScriptHostDiagnostics::ManifestInvalid,
                 "Verified SagaScript behavior/action/capability arrays are required.");
            return result;
        }
        CapabilitySet globalCapabilities;
        for (const auto& capability : capabilities["capabilities"])
            if (!capability.is_string() || capability.get_ref<const std::string&>().empty() ||
                !globalCapabilities.insert(capability.get<std::string>()).second)
            {
                fail(ScriptHostDiagnostics::InvalidCapabilityMetadata,
                     "Capability identities must be non-empty and unique.");
                return result;
            }
        auto semanticOperations = std::make_shared<SagaOperationCatalog>();
        for (const auto& operation : operationCatalog["operations"])
        {
            SagaShared::Api::SagaOperationDescriptor descriptor;
            descriptor.operationId.value = operation.value("operationId", std::string{});
            descriptor.apiId.value = operation.value("apiId", std::string{});
            descriptor.packageId = operation.value("packageId", std::string{});
            descriptor.moduleId = operation.value("module", std::string{});
            const auto apiLevel = operation.value("apiLevel", std::string{});
            const auto effect = operation.value("effect", std::string{});
            descriptor.apiLevel = apiLevel == "High" ? SagaShared::Api::SagaApiLevel::High
                                                       : SagaShared::Api::SagaApiLevel::Low;
            if (effect == "ReadAuthoritativeState")
                descriptor.effect = SagaShared::Scripting::ScriptSideEffect::ReadAuthoritativeState;
            else if (effect == "WriteAuthoritativeState")
                descriptor.effect = SagaShared::Scripting::ScriptSideEffect::WriteAuthoritativeState;
            else
            {
                fail(ScriptHostDiagnostics::ManifestInvalid,
                     "Semantic operation effect is unsupported by the current runtime.");
                return result;
            }
            descriptor.requiredCapabilities =
                ReadStringArrayField(operation, "requiredCapabilities");
            descriptor.runtimeBinding = operation.value("runtimeBinding", std::string{});
            descriptor.csharpBinding = operation.value("csharpBinding", std::string{});
            descriptor.csharpAvailable = operation.value("csharp", false);
            descriptor.blocksAvailable = operation.value("blocks", false);
            descriptor.packageGenerationId = request.packageGenerationId;
            descriptor.packageGenerationHash = request.packageGenerationHash;
            if ((apiLevel != "High" && apiLevel != "Low") || !descriptor.csharpAvailable ||
                !semanticOperations->Register(std::move(descriptor)))
            {
                fail(ScriptHostDiagnostics::ManifestInvalid,
                     "Semantic operation identities and descriptors must be valid and unique.");
                return result;
            }
        }
        packageState.operationCatalog = std::move(semanticOperations);
        packageState.packageGenerationId = request.packageGenerationId;
        packageState.packageGenerationHash = request.packageGenerationHash;
        std::set<std::string> behaviorIds;
        std::set<std::string> sourceSymbolIds;
        std::set<std::string> behaviorModuleIds;
        std::map<std::pair<std::string, std::string>, std::string> behaviorActions;
        for (const auto& behavior : behaviors["behaviors"])
        {
            const auto behaviorId = behavior.value("behaviorId", std::string{});
            if (behaviorSchemaV4)
            {
                const auto moduleId = behavior.value("behaviorModuleId", std::string{});
                const auto sourceSymbolId = behavior.value("sourceSymbolId", std::string{});
                const auto identityKind = behavior.value("identityKind", std::string{});
                const auto language = behavior.value("language", std::string{});
                const bool canonical = identityKind == "CanonicalModuleMetadata" &&
                    moduleId == behaviorId && moduleId.starts_with("behavior://") &&
                    behaviorModuleIds.insert(moduleId).second;
                const bool legacy = identityKind == "LegacyCSharpTypeIdentity" &&
                    moduleId.empty() && sourceSymbolId == behaviorId;
                if (language != "csharp" || sourceSymbolId.empty() ||
                    !sourceSymbolIds.insert(sourceSymbolId).second || (!canonical && !legacy))
                {
                    fail(ScriptHostDiagnostics::ManifestInvalid,
                         "Behavior module, source symbol, language, or legacy identity metadata is invalid.");
                    return result;
                }
            }
            if (behaviorId.empty() || !behaviorIds.insert(behaviorId).second ||
                !behavior.contains("capabilities") || !behavior["capabilities"].is_array() ||
                !behavior.contains("actions") || !behavior["actions"].is_array() ||
                !behavior.contains("stateAccesses") || !behavior["stateAccesses"].is_array() ||
                (behaviorSchemaV3 &&
                 (!behavior.contains("configurationAccesses") ||
                  !behavior["configurationAccesses"].is_array() ||
                  !behavior.contains("inputAccesses") ||
                  !behavior["inputAccesses"].is_array() ||
                  !behavior.contains("entityIds") ||
                  !behavior["entityIds"].is_array() ||
                  !behavior.contains("runtimeRequests") ||
                  !behavior["runtimeRequests"].is_array())))
            {
                fail(ScriptHostDiagnostics::ManifestInvalid,
                     "Behavior identities must be non-empty and unique.");
                return result;
            }
            auto& granted = packageState.grantedCapabilitiesByScriptId[behaviorId];
            for (const auto& capability : behavior["capabilities"])
            {
                if (!capability.is_string() ||
                    !globalCapabilities.contains(capability.get<std::string>()) ||
                    !granted.insert(capability.get<std::string>()).second)
                {
                    fail(ScriptHostDiagnostics::CapabilityGrantUnexpected,
                         "Behavior capabilities must be unique members of the verified grant set.");
                    return result;
                }
            }
            std::set<std::tuple<std::string, std::string, std::string>> stateAccesses;
            for (const auto& access : behavior["stateAccesses"])
            {
                const auto operation = access.value("operation", std::string{});
                const auto valueType = access.value("valueType", std::string{});
                const auto key = access.value("key", std::string{});
                const bool supported =
                    (operation == "SetBool" && valueType == "Bool") ||
                    (behaviorSchemaV3 &&
                     ((operation == "SetInt32" && valueType == "Int32") ||
                      (operation == "AddInt32" && valueType == "Int32") ||
                      (operation == "SetDouble" && valueType == "Double") ||
                      (operation == "SetString" && valueType == "String")));
                if (!access.is_object() || access.size() != 3 ||
                    !supported || key.empty() ||
                    !stateAccesses.emplace(operation, valueType, key).second ||
                    !granted.contains("Gameplay.State.ReadWrite"))
                {
                    fail(ScriptHostDiagnostics::ManifestInvalid,
                         "Behavior state accesses must be unique supported operations backed "
                         "by the verified state capability.");
                    return result;
                }
            }
            if (behaviorSchemaV3)
            {
                std::set<std::tuple<std::string, std::string, std::string>>
                    configurationAccesses;
                for (const auto& access : behavior["configurationAccesses"])
                {
                    const auto operation =
                        access.value("operation", std::string{});
                    const auto valueType =
                        access.value("valueType", std::string{});
                    const auto key = access.value("key", std::string{});
                    const bool supported =
                        (operation == "GetInt32" && valueType == "Int32") ||
                        (operation == "GetDouble" && valueType == "Double") ||
                        (operation == "GetString" && valueType == "String");
                    if (!access.is_object() || access.size() != 3 ||
                        !supported || key.empty() ||
                        !configurationAccesses.emplace(
                            operation, valueType, key).second ||
                        !granted.contains("Gameplay.Configuration.Read"))
                    {
                        fail(ScriptHostDiagnostics::ManifestInvalid,
                            "Behavior configuration accesses must be unique typed reads "
                            "backed by the verified configuration capability.");
                        return result;
                    }
                }
                std::set<std::tuple<std::string, std::string, std::string>>
                    inputAccesses;
                for (const auto& access : behavior["inputAccesses"])
                {
                    const auto operation =
                        access.value("operation", std::string{});
                    const auto valueType =
                        access.value("valueType", std::string{});
                    const auto key = access.value("key", std::string{});
                    const bool context = operation == "PushContext" || operation == "PopContext" ||
                        operation == "IsContextActive";
                    const bool supported =
                        ((context || operation == "Pressed" || operation == "Held" ||
                          operation == "Released") && valueType == "Bool") ||
                        (operation == "GetValue" && valueType == "Double") ||
                        (operation == "GetVector" && valueType == "Vector2");
                    if (!access.is_object() || access.size() != 3 ||
                        !supported || key.empty() ||
                        !inputAccesses.emplace(operation, valueType, key).second ||
                        !granted.contains(context ? "Gameplay.Input.Context" : "Gameplay.Input.Read"))
                    {
                        fail(ScriptHostDiagnostics::ManifestInvalid,
                            "Behavior input accesses must be unique typed operations backed "
                            "by the verified input capability.");
                        return result;
                    }
                }
                std::set<std::string> entityIds;
                for (const auto& entityId : behavior["entityIds"])
                    if (!entityId.is_string() ||
                        entityId.get_ref<const std::string&>().empty() ||
                        !entityIds.insert(entityId.get<std::string>()).second ||
                        !granted.contains("Gameplay.World.FindEntity"))
                    {
                        fail(ScriptHostDiagnostics::ManifestInvalid,
                            "Behavior entity ids must be unique and backed by the "
                            "verified entity-lookup capability.");
                        return result;
                    }
                std::set<std::string> runtimeRequests;
                for (const auto& runtimeRequest : behavior["runtimeRequests"])
                    if (!runtimeRequest.is_string() ||
                        runtimeRequest.get<std::string>() != "Exit" ||
                        !runtimeRequests.insert("Exit").second ||
                        !granted.contains("Runtime.Exit"))
                    {
                        fail(ScriptHostDiagnostics::ManifestInvalid,
                            "Behavior runtime requests must be unique allowlisted requests "
                            "backed by the verified runtime capability.");
                        return result;
                    }
            }
            for (const auto& action : behavior["actions"])
            {
                const auto actionId = action.value("actionId", std::string{});
                const auto method = action.value("method", std::string{});
                if (actionId.empty() || method.empty() ||
                    !action.value("publiclyInvocable", false) ||
                    action.value("attributeTypeId", std::string{}) !=
                        "SagaEngine.Scripting.SagaActionAttribute" ||
                    !behaviorActions.emplace(std::make_pair(behaviorId, actionId), method).second)
                {
                    fail(ScriptHostDiagnostics::ManifestInvalid,
                         "Behavior actions must be unique, attributed, and publicly invocable.");
                    return result;
                }
            }
        }
        std::set<std::pair<std::string, std::string>> actionIds;
        for (const auto& action : actions["actions"])
        {
            const auto behaviorId = action.value("behaviorId", std::string{});
            const auto actionId = action.value("actionId", std::string{});
            const auto method = action.value("method", std::string{});
            const auto behaviorAction = behaviorActions.find({behaviorId, actionId});
            if (!behaviorIds.contains(behaviorId) || actionId.empty() ||
                !action.value("publiclyInvocable", false) || method.empty() ||
                action.value("attributeTypeId", std::string{}) !=
                    "SagaEngine.Scripting.SagaActionAttribute" ||
                behaviorAction == behaviorActions.end() || behaviorAction->second != method ||
                !actionIds.emplace(behaviorId, actionId).second)
            {
                fail(ScriptHostDiagnostics::ManifestInvalid,
                     "Named actions must be unique, public, and mapped to a verified behavior.");
                return result;
            }
        }
    }
    catch (const nlohmann::json::exception&)
    {
        fail(ScriptHostDiagnostics::ManifestInvalid,
             "Verified SagaScript manifest fields have invalid JSON types.");
        return result;
    }
    if ((!compiledAhead && !ValidateRuntimeConfig(request.runtimeConfig.path, result.diagnostics)) ||
        !EnsureRuntime(request.runtimeConfig.path, result.diagnostics))
        return result;
    std::array<char, kBridgeErrorBufferSize> error{};
    std::int64_t bridgePackageHandle = 0;
    const auto status = static_cast<BridgeStatus>(
        loadAssembly(request.assembly.path.string().c_str(),
                     error.data(),
                     static_cast<int>(error.size()),
                     &bridgePackageHandle));
    if (status != BridgeStatus::Ok)
    {
        fail(ScriptHostDiagnostics::AssemblyLoadFailed,
             "Verified SagaScript assembly failed managed loading.",
             request.assembly.path);
        result.diagnostics.back().metadata["bridgeError"] = BridgeError(error);
        return result;
    }
    packageState.managedPackages.push_back({bridgePackageHandle, request.assembly.path});
    const auto packageHandle = nextPackageHandle++;
    packages.emplace(packageHandle, std::move(packageState));
    result.succeeded = true;
    result.package.value = packageHandle;
    return result;
}

[[nodiscard]] ScriptPackageLoadResult CSharpScriptHost::Impl::LoadPackage(
    const ScriptPackageLoadRequest& request)
{
    ScriptPackageLoadResult result;
    const auto packageRoot = NormalizeRoot(request.packageRoot);
    const auto manifestPath = ResolvePackagePath(packageRoot, request.scriptArtifactManifest);
    const auto artifacts = LoadArtifactEntries(manifestPath, result);
    if (!artifacts.has_value())
    {
        return result;
    }

    if (artifacts->empty())
    {
        result.diagnostics.push_back(
            MakeDiagnostic(ScriptHostDiagnostics::ManifestInvalid,
                           "Invalid script artifact manifest",
                           "Script artifact manifest contains no loadable artifacts."));
        result.diagnostics.back().metadata["manifestPath"] = manifestPath.generic_string();
        return result;
    }

    const auto runtimeConfigPath = ResolvePackagePath(packageRoot,
                                                      artifacts->front().runtimeConfigPath);
    if (!std::filesystem::exists(runtimeConfigPath))
    {
        result.diagnostics.push_back(
            MakeDiagnostic(ScriptHostDiagnostics::RuntimeConfigMissing,
                           "Script runtimeconfig missing",
                           "C# script host could not open the runtimeconfig file."));
        result.diagnostics.back().metadata["runtimeConfigPath"] =
            runtimeConfigPath.generic_string();
        return result;
    }

    if (!ValidateRuntimeConfig(runtimeConfigPath, result.diagnostics))
    {
        return result;
    }

    if (!EnsureRuntime(runtimeConfigPath, result.diagnostics))
    {
        return result;
    }

    PackageState packageState;
    const auto releaseStagedPackages = [&] {
        if (releasePackage == nullptr)
        {
            return;
        }
        for (const auto& managedPackage : packageState.managedPackages)
        {
            static_cast<void>(releasePackage(managedPackage.bridgeHandle));
        }
        packageState.managedPackages.clear();
    };
    for (const auto& artifact : *artifacts)
    {
        if (artifact.scriptId.empty())
        {
            continue;
        }

        auto& granted = packageState.grantedCapabilitiesByScriptId[artifact.scriptId];
        granted.insert(artifact.grantedCapabilities.begin(), artifact.grantedCapabilities.end());
    }

    std::vector<std::filesystem::path> loadedAssemblies;
    for (const auto& artifact : *artifacts)
    {
        const auto assemblyPath = ResolvePackagePath(packageRoot, artifact.assemblyPath);
        if (std::find(loadedAssemblies.begin(), loadedAssemblies.end(), assemblyPath) !=
            loadedAssemblies.end())
        {
            continue;
        }

        if (!std::filesystem::exists(assemblyPath))
        {
            result.diagnostics.push_back(
                MakeDiagnostic(ScriptHostDiagnostics::AssemblyLoadFailed,
                               "Managed script assembly missing",
                               "C# script host could not open the script assembly."));
            result.diagnostics.back().metadata["assemblyPath"] = assemblyPath.generic_string();
            releaseStagedPackages();
            return result;
        }

        std::array<char, kBridgeErrorBufferSize> error{};
        std::int64_t bridgePackageHandle = 0;
        const auto status = static_cast<BridgeStatus>(loadAssembly(assemblyPath.string().c_str(),
                                                                   error.data(),
                                                                   static_cast<int>(error.size()),
                                                                   &bridgePackageHandle));
        if (status != BridgeStatus::Ok)
        {
            auto diagnostic = MakeDiagnostic(ScriptHostDiagnostics::AssemblyLoadFailed,
                                             "Managed script assembly load failed",
                                             "C# script host failed to load a script assembly.");
            diagnostic.metadata["assemblyPath"] = assemblyPath.generic_string();
            diagnostic.metadata["bridgeError"] = BridgeError(error);
            result.diagnostics.push_back(std::move(diagnostic));
            releaseStagedPackages();
            return result;
        }

        loadedAssemblies.push_back(assemblyPath);
        packageState.managedPackages.push_back(ManagedPackage{
            bridgePackageHandle,
            assemblyPath,
        });
    }

    const auto packageHandle = nextPackageHandle++;
    packages.emplace(packageHandle, std::move(packageState));
    result.succeeded = true;
    result.package.value = packageHandle;
    return result;
}

[[nodiscard]] std::optional<std::vector<CSharpScriptHost::Impl::ArtifactEntry>>
CSharpScriptHost::Impl::LoadArtifactEntries(const std::filesystem::path& manifestPath,
                                            ScriptPackageLoadResult& result)
{
    std::ifstream input(manifestPath);
    if (!input.is_open())
    {
        result.diagnostics.push_back(
            MakeDiagnostic(ScriptHostDiagnostics::ManifestMissing,
                           "Script artifact manifest missing",
                           "C# script host could not open the script artifact manifest."));
        result.diagnostics.back().metadata["manifestPath"] = manifestPath.generic_string();
        return std::nullopt;
    }

    nlohmann::json root;
    try
    {
        input >> root;
    }
    catch (const nlohmann::json::exception& exception)
    {
        result.diagnostics.push_back(MakeDiagnostic(
            ScriptHostDiagnostics::ManifestInvalid,
            "Invalid script artifact manifest",
            std::string("C# script host could not parse the manifest: ") + exception.what()));
        result.diagnostics.back().metadata["manifestPath"] = manifestPath.generic_string();
        return std::nullopt;
    }

    if (!root.is_object() || !root.contains("artifacts") || !root["artifacts"].is_array())
    {
        result.diagnostics.push_back(MakeDiagnostic(ScriptHostDiagnostics::ManifestInvalid,
                                                    "Invalid script artifact manifest",
                                                    "C# script host requires an artifacts array."));
        result.diagnostics.back().metadata["manifestPath"] = manifestPath.generic_string();
        return std::nullopt;
    }

    std::vector<ArtifactEntry> artifacts;
    for (const auto& artifact : root["artifacts"])
    {
        if (!artifact.is_object() || !HasStringField(artifact, "assemblyPath") ||
            !HasStringField(artifact, "runtimeConfigPath"))
        {
            continue;
        }

        artifacts.push_back(ArtifactEntry{
            ReadStringField(artifact, "assemblyPath"),
            ReadStringField(artifact, "runtimeConfigPath"),
            HasStringField(artifact, "scriptId") ? ReadStringField(artifact, "scriptId")
                                                 : std::string{},
            ReadStringArrayField(artifact, "grantedCapabilities"),
        });
    }

    return artifacts;
}

} // namespace SagaEngine::Scripting
