// SPDX-License-Identifier: MPL-2.0

#include "RuntimeScriptContracts.h"

#include "RuntimeArtifactSession.h"
#include "RuntimeLaunchSession.h"
#include "RuntimePlayWarnings.h"
#include "RuntimeUiSession.h"

#include <algorithm>
#include <cstdio>

namespace SagaRuntimeApp
{
using Json = nlohmann::json;
namespace Play = SagaRuntime::Play;
namespace Scripting = SagaEngine::Scripting;

std::optional<RuntimePlayError> RuntimeScriptContracts::Read(
    const Play::ResolvedLocalLaunchEnvelope& envelope, const RuntimePlayArtifacts& artifacts)
{
    const auto& launch = artifacts.launch;
    try
    {
        namedActions = Json::parse(RuntimeLaunchSession::ReadFile(
            envelope.artifacts.at(launch.namedActions.logicalId)));
        behaviorManifest = Json::parse(RuntimeLaunchSession::ReadFile(
            envelope.artifacts.at(launch.behaviors.logicalId)));
        capabilityManifest = Json::parse(RuntimeLaunchSession::ReadFile(
            envelope.artifacts.at(launch.capabilities.logicalId)));
        if (launch.schemaVersion >= 3)
        {
            behaviorModuleCatalog = Json::parse(RuntimeLaunchSession::ReadFile(
                envelope.artifacts.at(launch.behaviorModules.logicalId)));
            behaviorArtifactCatalog = Json::parse(RuntimeLaunchSession::ReadFile(
                envelope.artifacts.at(launch.behaviorArtifacts.logicalId)));
        }
    }
    catch (const Json::exception&)
    {
        return RuntimePlayError{"Runtime.Script.NamedActionsInvalid",
            "Named-action manifest is malformed.", "ScriptLoadFailure"};
    }
    behaviorSchema = behaviorManifest.value("schemaVersion", -1);
    if ((behaviorSchema != 2 && behaviorSchema != 3 && behaviorSchema != 4) ||
        !behaviorManifest.contains("behaviors") ||
        !behaviorManifest["behaviors"].is_array())
        return RuntimePlayError{"Runtime.Script.StateContractMissing",
            "Verified Play requires behavior manifest schema version 2, 3, or 4.",
            "ScriptLoadFailure"};
    if (auto error = ReadStatePolicy()) return error;
    return ReadInputPolicy(artifacts.input);
}

std::optional<RuntimePlayError> RuntimeScriptContracts::ReadStatePolicy()
{
    try
    {
        for (const auto& behavior : behaviorManifest["behaviors"])
        {
            const auto behaviorId = behavior.value("behaviorId", std::string{});
            if (behaviorId.empty() || !behavior.contains("stateAccesses") ||
                !behavior["stateAccesses"].is_array())
                return RuntimePlayError{"Runtime.Script.StateContractInvalid",
                    "Behavior state-access policy is missing or malformed.",
                    "ScriptLoadFailure"};
            auto& keys = stateWrites[behaviorId];
            for (const auto& access : behavior["stateAccesses"])
            {
                if (!access.is_object() || access.size() != 3 ||
                    access.value("key", std::string{}).empty())
                    return RuntimePlayError{"Runtime.Script.StateContractInvalid",
                        "Behavior state-access policy contains an unsupported or duplicate entry.",
                        "ScriptLoadFailure"};
                const auto operation = access.value("operation", std::string{});
                const auto valueType = access.value("valueType", std::string{});
                const bool knownType = valueType == "Bool" || valueType == "Int32" ||
                    valueType == "Double" || valueType == "String";
                const bool knownOperation = operation == "GetBool" ||
                    operation == "GetInt32" || operation == "GetDouble" ||
                    operation == "GetString" || operation == "AddInt32" ||
                    operation == "SetBool" || operation == "SetInt32" ||
                    operation == "SetDouble" || operation == "SetString";
                if (!knownType || !knownOperation)
                    return RuntimePlayError{"Runtime.Script.StateContractInvalid",
                        "Behavior state-access policy contains an unsupported operation.",
                        "ScriptLoadFailure"};
                if (operation.starts_with("Set") || operation == "AddInt32")
                {
                    const auto [item, inserted] =
                        keys.emplace(access.value("key", std::string{}), valueType);
                    if (!inserted && item->second != valueType)
                        return RuntimePlayError{"Runtime.Script.StateContractInvalid",
                            "One typed state key cannot have conflicting value types.",
                            "ScriptLoadFailure"};
                }
            }
        }
    }
    catch (const Json::exception&)
    {
        return RuntimePlayError{"Runtime.Script.StateContractInvalid",
            "Behavior state-access policy contains invalid field types.",
            "ScriptLoadFailure"};
    }
    return std::nullopt;
}

namespace
{
/// The behavior's class name for a person, its id when it has none.
std::string BehaviorName(const Json& behavior)
{
    const auto type = behavior.value("declaringType", std::string{});
    if (!type.empty()) return type.substr(type.find_last_of('.') + 1);
    return behavior.value("behaviorId", std::string{"A behavior"});
}
} // namespace

void RuntimeScriptContracts::Warn(std::string message)
{
    if (std::find(warnings.begin(), warnings.end(), message) == warnings.end())
        warnings.push_back(std::move(message));
}

std::optional<RuntimePlayError> RuntimeScriptContracts::ReadInputPolicy(
    const Play::RuntimeInputMapArtifact& input)
{
    if (behaviorSchema < 3) return std::nullopt;
    std::set<std::string> authoredContexts;
    for (const auto& context : input.contexts) authoredContexts.insert(context.contextId);
    std::map<std::string, std::string> authoredInputActions;
    for (const auto& action : input.actions)
        authoredInputActions.emplace(action.actionId, action.valueType);
    for (const auto& interaction : input.interactions)
        authoredInputActions.emplace(interaction.actionId, "Button");
    try
    {
        for (const auto& behavior : behaviorManifest["behaviors"])
        {
            const auto behaviorId = behavior.value("behaviorId", std::string{});
            if (!behavior.contains("inputAccesses") ||
                !behavior["inputAccesses"].is_array())
                return RuntimePlayError{"Runtime.Script.InputContractInvalid",
                    "Behavior logical-input policy is missing or malformed.",
                    "ScriptLoadFailure"};
            auto& actions = inputReads[behaviorId];
            for (const auto& access : behavior["inputAccesses"])
            {
                const auto actionId = access.value("key", std::string{});
                const auto operation = access.value("operation", std::string{});
                if (operation == "PushContext" || operation == "PopContext" ||
                    operation == "IsContextActive")
                {
                    if (access.size() != 3 || access.value("valueType", std::string{}) != "Bool")
                        return RuntimePlayError{"Runtime.Script.InputContractInvalid",
                            "Behavior input-context policy is malformed.", "ScriptLoadFailure"};
                    // A context the controls file lacks is granted nothing: the
                    // behavior's push and pop do nothing, and the game still starts.
                    if (!authoredContexts.contains(actionId))
                    {
                        Warn(BehaviorName(behavior) + " uses the input context \"" + actionId +
                             "\", which the project's controls file does not have. It does nothing.");
                        continue;
                    }
                    using Operation = RuntimeScriptInputPort::Operation;
                    inputContexts[behaviorId][actionId].insert(operation == "PushContext"
                        ? Operation::Push : operation == "PopContext" ? Operation::Pop : Operation::IsActive);
                    continue;
                }
                const auto valueType = access.value("valueType", std::string{});
                const bool vector = operation == "GetVector" && valueType == "Vector2";
                const bool value = operation == "GetValue" && valueType == "Double";
                const bool button = (operation == "Pressed" || operation == "Held" ||
                                     operation == "Released") && valueType == "Bool";
                if (!access.is_object() || access.size() != 3 || actionId.empty() ||
                    !(vector || value || button))
                    return RuntimePlayError{"Runtime.Script.InputContractInvalid",
                        "Behavior logical-input policy contains an unsupported entry.", "ScriptLoadFailure"};
                // An exact action or interaction always wins, even on a type
                // mismatch. Only a verified button read may name a keyboard key.
                const auto found = authoredInputActions.find(actionId);
                if (found == authoredInputActions.end())
                {
                    if (button && SagaEngine::Input::ParseKeyboardKeys(actionId))
                    {
                        actions.insert(actionId);
                        continue;
                    }
                    Warn(BehaviorName(behavior) + " reads the input action \"" + actionId +
                         "\", which the project's controls file does not have. It reads as " +
                         (vector || value ? "zero." : "not pressed."));
                    continue;
                }
                const bool fits = vector ? found->second == "Axis2D"
                    : value ? found->second != "Axis2D" : found->second == "Button";
                if (!fits)
                {
                    const char* wanted = vector ? "Axis2D" : value ? "Button or Axis1D" : "Button";
                    Warn(BehaviorName(behavior) + " reads the input action \"" + actionId + "\" as " +
                         wanted + ", but the controls file makes it " + found->second + ". It reads as " +
                         (vector || value ? "zero." : "not pressed."));
                    continue;
                }
                actions.insert(actionId);
            }
        }
    }
    catch (const Json::exception&)
    {
        return RuntimePlayError{"Runtime.Script.InputContractInvalid",
            "Behavior logical-input policy contains invalid field types.",
            "ScriptLoadFailure"};
    }
    return std::nullopt;
}

std::optional<RuntimePlayError> RuntimeScriptContracts::ValidateCatalog(
    const Play::CanonicalRuntimeLaunchManifest& launch,
    Scripting::BehaviorBackendCatalog& backendCatalog)
{
    if (behaviorSchema != 4) return std::nullopt;
    if (launch.schemaVersion < 3 || behaviorModuleCatalog.value("schemaVersion", -1) != 1 ||
        behaviorModuleCatalog.value("projectId", std::string{}) != launch.projectId ||
        behaviorModuleCatalog.value("packageGenerationId", std::string{}) !=
            launch.packageGeneration.logicalId ||
        !behaviorModuleCatalog.contains("modules") ||
        !behaviorModuleCatalog["modules"].is_array() ||
        behaviorArtifactCatalog.value("schemaVersion", -1) != 1 ||
        behaviorArtifactCatalog.value("projectId", std::string{}) != launch.projectId ||
        behaviorArtifactCatalog.value("packageGenerationId", std::string{}) !=
            launch.packageGeneration.logicalId ||
        !behaviorArtifactCatalog.contains("artifacts") ||
        !behaviorArtifactCatalog["artifacts"].is_array() ||
        behaviorArtifactCatalog["artifacts"].size() != 1)
        return RuntimePlayError{"Runtime.Script.GenericCatalogInvalid",
            "Verified behavior module and artifact catalogs are missing or inconsistent.",
            "ScriptLoadFailure"};
    for (const auto& item : behaviorModuleCatalog["modules"])
    {
        if (!item.is_object() || !item.contains("sourceIdentity") ||
            !item["sourceIdentity"].is_object() || !item.contains("ownership") ||
            !item["ownership"].is_object())
            return RuntimePlayError{"Runtime.Script.ModuleCatalogInvalid",
                "Behavior module descriptor shape is invalid.", "ScriptLoadFailure"};
        const auto source = item.value("sourceIdentity", Json::object());
        const auto ownership = item.value("ownership", Json::object());
        SagaShared::Behavior::BehaviorModuleDescriptor descriptor;
        descriptor.moduleId.value = item.value("behaviorModuleId", std::string{});
        descriptor.source.language.value = item.value("language", std::string{});
        descriptor.source.sourceSymbolId = source.value("sourceSymbolId", std::string{});
        descriptor.source.sourcePath = source.value("sourcePath", std::string{});
        descriptor.projectId = item.value("projectId", std::string{});
        descriptor.packageGenerationId =
            item.value("packageGenerationId", std::string{});
        for (const auto& capability : item.value("requestedCapabilities", Json::array()))
            if (capability.is_string())
                descriptor.requestedCapabilities.push_back(capability.get<std::string>());
        for (const auto& path : item.value("sourceInventory", Json::array()))
            if (path.is_string()) descriptor.sourceInventory.push_back(path.get<std::string>());
        const auto backend = backendCatalog.Resolve(descriptor.source.language);
        if (!descriptor.moduleId.IsValid() || descriptor.projectId != launch.projectId ||
            descriptor.packageGenerationId != launch.packageGeneration.logicalId ||
            ownership.value("kind", std::string{}) != "project" ||
            ownership.value("ownerId", std::string{}) != launch.projectId ||
            descriptor.source.sourceSymbolId.empty() || descriptor.source.sourcePath.empty() ||
            source.value("identityKind", std::string{}) != "CanonicalModuleMetadata" ||
            descriptor.sourceInventory.empty() || !backend.succeeded ||
            !behaviorModules.emplace(descriptor.moduleId.value, std::move(descriptor)).second)
            return RuntimePlayError{"Runtime.Script.ModuleCatalogInvalid",
                "Behavior module identity, source owner, language, or uniqueness is invalid.",
                "ScriptLoadFailure"};
    }
    const auto& artifact = behaviorArtifactCatalog["artifacts"].front();
    if (!artifact.is_object())
        return RuntimePlayError{"Runtime.Script.ArtifactCatalogInvalid",
            "Behavior artifact descriptor shape is invalid.", "ScriptLoadFailure"};
    SagaShared::Behavior::BehaviorArtifactDescriptor artifactDescriptor;
    artifactDescriptor.artifactId = artifact.value("artifactId", std::string{});
    artifactDescriptor.language.value = artifact.value("language", std::string{});
    artifactDescriptor.format = artifact.value("format", std::string{});
    artifactDescriptor.artifactHash = artifact.value("artifactHash", std::string{});
    artifactDescriptor.packageGenerationId =
        artifact.value("packageGenerationId", std::string{});
    std::set<std::string> artifactModules;
    for (const auto& id : artifact.value("behaviorModuleIds", Json::array()))
        if (id.is_string())
        {
            artifactModules.insert(id.get<std::string>());
            artifactDescriptor.behaviorModuleIds.push_back(id.get<std::string>());
        }
    std::set<std::string> catalogModules;
    for (const auto& [id, descriptor] : behaviorModules)
        catalogModules.insert(id);
    for (const auto& payload : artifact.value("payloadArtifacts", Json::array()))
        if (payload.is_object())
            artifactDescriptor.payloadArtifacts.emplace(
                payload.value("artifactId", std::string{}),
                payload.value("hash", std::string{}));
    const auto artifactBackend = backendCatalog.Resolve(artifactDescriptor.language);
    if (!artifactBackend.succeeded ||
        artifactDescriptor.artifactHash != launch.scriptAssembly.hash ||
        artifactDescriptor.packageGenerationId !=
            launch.packageGeneration.logicalId || artifactModules != catalogModules ||
        !artifactBackend.backend->ValidateArtifact(artifactDescriptor).succeeded)
        return RuntimePlayError{"Runtime.Script.ArtifactCatalogInvalid",
            "Behavior artifact descriptor does not match its verified backend payload.",
            "ScriptLoadFailure"};
    return std::nullopt;
}

std::optional<RuntimePlayError> RuntimeScriptContracts::Validate(
    const RuntimePlayArtifacts& artifacts, const RuntimeWorld& world,
    Scripting::BehaviorBackendCatalog& backendCatalog)
{
    for (const auto& action : namedActions.value("actions", Json::array()))
        if (action.value("publiclyInvocable", false))
            methods.emplace(std::make_pair(action.value("behaviorId", std::string{}),
                action.value("actionId", std::string{})), action.value("method", std::string{}));

    std::map<std::string, std::set<std::string>> behaviorCapabilities;
    if (auto error = ValidateCatalog(artifacts.launch, backendCatalog)) return error;
    std::set<std::string> grantedCapabilities;
    for (const auto& capability : capabilityManifest.value("capabilities", Json::array()))
        if (capability.is_string()) grantedCapabilities.insert(capability.get<std::string>());
    for (const auto& behavior : behaviorManifest.value("behaviors", Json::array()))
    {
        const auto behaviorId = behavior.value("behaviorId", std::string{});
        const auto language = behaviorSchema == 4
            ? behavior.value("language", std::string{}) : std::string{"csharp"};
        const auto backend = backendCatalog.Resolve({language});
        if (!backend.succeeded)
            return RuntimePlayError{"Runtime.Script.BackendUnavailable", backend.message,
                "ScriptLoadFailure"};
        auto& grants = behaviorCapabilities[behaviorId];
        for (const auto& capability : behavior.value("capabilities", Json::array()))
            if (capability.is_string()) grants.insert(capability.get<std::string>());
        const auto moduleId = behavior.value("behaviorModuleId", std::string{});
        if (!moduleId.empty())
        {
            const auto descriptor = behaviorModules.find(moduleId);
            if (descriptor == behaviorModules.end() || behaviorId != moduleId ||
                descriptor->second.source.language.value != language ||
                descriptor->second.source.sourceSymbolId !=
                    behavior.value("sourceSymbolId", std::string{}))
                return RuntimePlayError{"Runtime.Script.ModuleCatalogInvalid",
                    "Behavior manifest does not match the verified module catalog.",
                    "ScriptLoadFailure"};
            const std::set<std::string> descriptorCapabilities(
                descriptor->second.requestedCapabilities.begin(),
                descriptor->second.requestedCapabilities.end());
            if (descriptorCapabilities != grants)
                return RuntimePlayError{"Runtime.Script.ModuleCatalogInvalid",
                    "Behavior capabilities do not match the verified module catalog.",
                    "ScriptLoadFailure"};
        }
    }

    const auto validateEntities = [&](const auto& entities) -> std::optional<RuntimePlayError>
    {
        for (const auto& entity : entities)
            for (const auto& behavior : entity.scriptBehaviors)
            {
                if (!behavior.enabled) continue;
                const auto grants = behaviorCapabilities.find(behavior.behaviorModuleId);
                if (grants == behaviorCapabilities.end())
                    return RuntimePlayError{"Runtime.Script.BehaviorManifestMismatch",
                        "Scene behavior is absent from the verified behavior manifest.", "ScriptLoadFailure"};
                for (const auto& capability : behavior.requiredCapabilities)
                    if (!grantedCapabilities.contains(capability) || !grants->second.contains(capability))
                        return RuntimePlayError{"Runtime.Script.CapabilityNotGranted",
                            "Scene behavior requests a capability absent from its verified grant.",
                            "ScriptLoadFailure"};
            }
        return std::nullopt;
    };
    if (auto error = validateEntities(world.Definitions())) return error;
    // Scenes the game can switch to are checked now, not in the middle of it.
    for (const auto& scene : artifacts.scenes)
        if (auto error = validateEntities(scene.artifact.entities)) return error;
    if (!artifacts.ui) return std::nullopt;
    std::vector<std::string> interfaceWarnings;
    auto error = RuntimeUiSession::ValidateBindings(*artifacts.ui, stateWrites, &interfaceWarnings);
    for (const auto& line : interfaceWarnings) WarnPlay("ui", "Runtime.Ui.BindingUnwritten", line);
    return error;
}

} // namespace SagaRuntimeApp
