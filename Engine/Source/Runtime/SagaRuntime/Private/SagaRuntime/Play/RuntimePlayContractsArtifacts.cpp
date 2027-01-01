// SPDX-License-Identifier: MPL-2.0
/// @file RuntimePlayContractsArtifacts.cpp
/// @brief Reading the verified input map, UI set and audio set artifacts, and
///        the script event bindings.

#include "SagaEngine/Core/Platform/ErrorText.h"
#include "SagaRuntime/Play/RuntimePlayContractsDetail.h"

#include <SagaEngine/Input/Mapping/DigitalActionMap.h>
#include "SagaRuntime/Play/RuntimePlayContracts.hpp"
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>
#include <tuple>
namespace SagaRuntime::Play
{
using namespace RuntimePlayContractsDetail;

static bool ReadInteraction(const Json& rule, const std::set<std::string>& buttons,
                            RuntimeInputInteraction& item)
{
    using namespace SagaEngine::Input;
    if (!ExactFields(rule, {"actionId", "type", "inputs", "durationMs", "windowMs"}) ||
        !NonEmptyString(rule, "actionId") || !NonEmptyString(rule, "type") ||
        !rule.contains("inputs") || !rule["inputs"].is_array()) return false;
    item.actionId = rule["actionId"].get<std::string>();
    item.type = rule["type"].get<std::string>();
    const auto type = ParseInteractionType(item.type);
    const auto time = [&](const char* key, std::uint32_t& result) {
        if (!rule.contains(key)) return true;
        const auto& value = rule[key];
        if (!value.is_number_unsigned() || value == 0 || value > 60000) return false;
        result = value.get<std::uint32_t>();
        return true;
    };
    if (!type || !time("durationMs", item.durationMs) || !time("windowMs", item.windowMs) ||
        !ValidInteraction(*type, rule["inputs"].size(), item.durationMs, item.windowMs)) return false;
    for (const auto& source : rule["inputs"])
    {
        if (!source.is_string()) return false;
        const auto& name = source.get_ref<const std::string&>();
        if (!buttons.contains(name) || (*type == InteractionType::Chord &&
            std::find(item.inputs.begin(), item.inputs.end(), name) != item.inputs.end())) return false;
        item.inputs.push_back(name);
    }
    return true;
}

ArtifactLoadResult<RuntimeInputMapArtifact> LoadRuntimeInputMapArtifact(
    const std::filesystem::path& path, const ContentPack* pack)
{
    std::error_code error;
    const auto bytes = pack ? pack->Read(path, error) : ReadFile(path, error);
    if (error && pack) return ArtifactFailure<RuntimeInputMapArtifact>(
        "Runtime.Content.ObjectInvalid", "Content.pak has a missing or damaged object.", path);
    if (error) return ArtifactFailure<RuntimeInputMapArtifact>("Runtime.Input.ReadFailed", SagaEngine::Core::ErrorText(error), path);
    Json root;
    try { root = Json::parse(bytes); }
    catch (const Json::exception& exception)
    { return ArtifactFailure<RuntimeInputMapArtifact>("Runtime.Input.JsonInvalid", exception.what(), path); }
    ArtifactLoadResult<RuntimeInputMapArtifact> result;
    if (!ValidateWrapper(root, "runtime.input-map", result.diagnostics)) return result;
    if (root.value("schemaVersion", -1) != 1)
        return ArtifactFailure<RuntimeInputMapArtifact>(
            "Runtime.Input.SchemaUnsupported",
            "Runtime input artifact schema must be 1.", path);
    const auto& payload = root["payload"];
    if (!ExactFields(payload, {"actions", "inputMapId", "contexts", "interactions"}) || !NonEmptyString(payload, "inputMapId") ||
        !payload.contains("actions") || !payload["actions"].is_array())
    { result.diagnostics.push_back(Error("Runtime.Input.PayloadInvalid", "Runtime input payload is invalid.")); return result; }
    RuntimeInputMapArtifact map;
    map.artifactId = root["artifactId"].get<std::string>();
    map.contentHash = root["contentHash"].get<std::string>();
    map.sourceHash = root["sourceHash"].get<std::string>();
    std::set<std::string> actionIds, contextIds;
    std::set<std::tuple<std::string, std::string, std::string>> physical;
    if (payload.contains("contexts"))
    {
        const auto& contexts = payload["contexts"];
        if (!contexts.is_array())
            return ArtifactFailure<RuntimeInputMapArtifact>("Runtime.Input.ContextInvalid",
                "Input contexts must be an array.", path);
        for (const auto& context : contexts)
        {
            if (!ExactFields(context, {"contextId", "priority", "enabled", "exclusive"}) ||
                !NonEmptyString(context, "contextId") || !context.contains("priority") ||
                !context["priority"].is_number_integer() || context["priority"] < INT32_MIN ||
                context["priority"] > INT32_MAX || !context.contains("enabled") ||
                !context["enabled"].is_boolean() || !context.contains("exclusive") ||
                !context["exclusive"].is_boolean())
                return ArtifactFailure<RuntimeInputMapArtifact>("Runtime.Input.ContextInvalid",
                    "Invalid input context fields.", path);
            const auto id = context["contextId"].get<std::string>();
            constexpr std::string_view first = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_";
            if (id.size() > 64 || first.find(id.front()) == std::string_view::npos ||
                id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789.-") !=
                    std::string::npos || !contextIds.insert(id).second)
                return ArtifactFailure<RuntimeInputMapArtifact>("Runtime.Input.ContextInvalid",
                    "Invalid or duplicate input context id.", path);
            map.contexts.push_back({id, context["priority"].get<int>(),
                context["enabled"].get<bool>(), context["exclusive"].get<bool>()});
        }
    }
    for (const auto& source : payload["actions"])
    {
        if (!ExactFields(source, {"actionId", "bindings", "displayName", "runtimeRole", "context", "consumeInput", "valueType"}) ||
            (source.contains("valueType") && source["valueType"] != "Button" &&
             source["valueType"] != "Axis1D" && source["valueType"] != "Axis2D") ||
            (source.contains("context") && (!NonEmptyString(source, "context") ||
             !contextIds.contains(source["context"].get<std::string>()))) ||
            (source.contains("consumeInput") && !source["consumeInput"].is_boolean()) ||
            !NonEmptyString(source, "runtimeRole") ||
            !NonEmptyString(source, "actionId") || !NonEmptyString(source, "displayName") ||
            !source.contains("bindings") || !source["bindings"].is_array() ||
            (source.value("runtimeRole", std::string{}) != "Gameplay" &&
             source.value("runtimeRole", std::string{}) != "UI"))
        { result.diagnostics.push_back(Error("Runtime.Input.ActionInvalid", "Runtime input action is invalid.")); continue; }
        RuntimeInputAction action;
        action.actionId = source["actionId"].get<std::string>();
        action.displayName = source["displayName"].get<std::string>();
        action.runtimeRole = source["runtimeRole"].get<std::string>();
        action.context = source.value("context", std::string{});
        action.consumeInput = source.value("consumeInput", true);
        action.valueType = source.value("valueType", "Button");
        using namespace SagaEngine::Input;
        const auto type = action.valueType == "Axis2D" ? ActionValueType::Axis2D :
                          action.valueType == "Axis1D" ? ActionValueType::Axis1D : ActionValueType::Button;
        if (type != ActionValueType::Button && source["bindings"].empty())
            result.diagnostics.push_back(Error("Runtime.Input.BindingInvalid", "Axis has no bindings.", action.actionId));
        if (!actionIds.insert(action.actionId).second) result.diagnostics.push_back(Error(
            "Runtime.Input.ActionDuplicate", "Runtime input action ids must be unique.", action.actionId));
        for (const auto& binding : source["bindings"])
        {
            if (!ExactFields(binding, {"control", "device", "displayLabel", "displayName", "direction", "processor"}) ||
                (binding.contains("direction") && !NonEmptyString(binding, "direction")) ||
                !NonEmptyString(binding, "device") || !NonEmptyString(binding, "control") ||
                !NonEmptyString(binding, "displayLabel") ||
                !NonEmptyString(binding, "displayName"))
            { result.diagnostics.push_back(Error("Runtime.Input.BindingInvalid", "Runtime physical binding is invalid.", action.actionId)); continue; }
            RuntimePhysicalBinding value{binding["device"].get<std::string>(),
                binding["control"].get<std::string>(), binding["displayLabel"].get<std::string>(),
                binding["displayName"].get<std::string>()};
            value.direction = binding.value("direction", "");
            const bool digital = ParseDigitalControl(value.device, value.control).has_value();
            if (binding.contains("processor"))
            {
                const auto& settings = binding["processor"];
                if (digital || !ExactFields(settings, {"deadZone", "saturation", "exponent", "invertX", "invertY"}) ||
                    (settings.contains("deadZone") && !settings["deadZone"].is_number()) ||
                    (settings.contains("saturation") && !settings["saturation"].is_number()) ||
                    (settings.contains("exponent") && !settings["exponent"].is_number()) ||
                    (settings.contains("invertX") && !settings["invertX"].is_boolean()) ||
                    (settings.contains("invertY") &&
                        (type != ActionValueType::Axis2D || !settings["invertY"].is_boolean())))
                    return ArtifactFailure<RuntimeInputMapArtifact>("Runtime.Input.ProcessorInvalid",
                        "Invalid axis processor fields.", path);
                value.deadZone = settings.value("deadZone", 0.15f);
                value.saturation = settings.value("saturation", 1.f);
                value.exponent = settings.value("exponent", 1.f);
                value.invertX = settings.value("invertX", false);
                value.invertY = settings.value("invertY", false);
            }
            const AxisProcessor processor{value.deadZone, value.saturation, value.exponent,
                                          value.invertX, value.invertY};
            const bool supported = type == ActionValueType::Button
                ? digital && value.direction.empty()
                : ParseAxisBinding(type, value.device, value.control, value.direction, processor).has_value();
            if (!supported || value.displayLabel != value.control ||
                value.displayName != value.device + " " + value.control)
                result.diagnostics.push_back(Error("Runtime.Input.BindingUnsupported", "Physical device/control/display contract is unsupported.", action.actionId));
            const auto claim = [&](std::string name) {
                if (!physical.emplace(action.context, value.device, name).second)
                    result.diagnostics.push_back(Error("Runtime.Input.BindingAmbiguous", "Physical binding maps ambiguously.", value.displayName));
            };
            if (value.control == "LeftStick") { claim("LeftX"); claim("LeftY"); }
            else if (value.control == "RightStick") { claim("RightX"); claim("RightY"); }
            else claim(value.control);
            action.bindings.push_back(std::move(value));
        }
        map.actions.push_back(std::move(action));
    }
    if (payload.contains("interactions"))
    {
        const auto& rules = payload["interactions"];
        if (!rules.is_array())
            return ArtifactFailure<RuntimeInputMapArtifact>("Runtime.Input.InteractionInvalid",
                "Input interactions must be an array.", path);
        std::set<std::string> buttons;
        for (const auto& action : map.actions)
            if (action.valueType == "Button" && !action.bindings.empty()) buttons.insert(action.actionId);
        for (const auto& rule : rules)
        {
            RuntimeInputInteraction item;
            if (!ReadInteraction(rule, buttons, item) || !actionIds.insert(item.actionId).second)
                return ArtifactFailure<RuntimeInputMapArtifact>("Runtime.Input.InteractionInvalid",
                    "Invalid interaction, duplicate output or missing source button.", path);
            map.interactions.push_back(std::move(item));
        }
    }
    if (result.diagnostics.empty()) result.value = std::move(map);
    return result;
}

ArtifactLoadResult<RuntimeUiSetArtifact> LoadRuntimeUiSetArtifact(
    const std::filesystem::path& path, const ContentPack* pack)
{
    std::error_code error;
    const auto bytes = pack ? pack->Read(path, error) : ReadFile(path, error);
    if (error && pack) return ArtifactFailure<RuntimeUiSetArtifact>(
        "Runtime.Content.ObjectInvalid", "Content.pak has a missing or damaged object.", path);
    if (error) return ArtifactFailure<RuntimeUiSetArtifact>(
        "Runtime.UI.ReadFailed", SagaEngine::Core::ErrorText(error), path);
    Json root;
    try { root = Json::parse(bytes); }
    catch (const Json::exception& exception)
    { return ArtifactFailure<RuntimeUiSetArtifact>("Runtime.UI.JsonInvalid", exception.what(), path); }
    ArtifactLoadResult<RuntimeUiSetArtifact> result;
    if (!ValidateWrapper(root, "runtime.ui-set", result.diagnostics)) return result;
    const auto& payload = root["payload"];
    const auto uiSchema = root.value("schemaVersion", -1);
    const bool fieldsValid = uiSchema == 1
        ? ExactFields(payload, {"aggregateManifestHash", "documents", "fonts", "images", "prompts",
                                "screenId", "stylesheets", "tool"})
        : uiSchema == 2 && ExactFields(payload, {"aggregateManifestHash", "documents",
              "fonts", "images", "inputLabelBindings", "localization", "progressBindings", "prompts", "schemaVersion", "screenId",
              "stylesheets", "templates", "textBindings", "tool"}) &&
          (!payload.contains("templates") || payload["templates"].is_array()) &&
          payload.value("schemaVersion", -1) == 2;
    if (!fieldsValid ||
        !IsSha256(payload.value("aggregateManifestHash", std::string{})) ||
        !NonEmptyString(payload, "screenId") || !payload.contains("documents") ||
        !payload["documents"].is_array() || payload["documents"].empty() ||
        !payload.contains("stylesheets") || !payload["stylesheets"].is_array() ||
        payload["stylesheets"].empty() || !payload.contains("fonts") ||
        !payload["fonts"].is_array() || payload["fonts"].empty() ||
        !payload.contains("prompts") || !payload["prompts"].is_array() ||
        (payload.contains("images") && !payload["images"].is_array()) ||
        (uiSchema == 1 && payload["prompts"].empty()) ||
        (uiSchema == 2 && payload.contains("progressBindings") && !payload["progressBindings"].is_array()) ||
        (uiSchema == 2 && (!payload.contains("textBindings") ||
            !payload["textBindings"].is_array() || payload["textBindings"].empty() ||
            // A screen may name no control, such as the engine's values panel.
            !payload.contains("inputLabelBindings") ||
            !payload["inputLabelBindings"].is_array())) ||
        !payload.contains("tool") ||
        !ExactFields(payload["tool"], {"name", "version"}) ||
        payload["tool"].value("name", std::string{}) != "sagapack" ||
        payload["tool"].value("version", std::string{}) != kContentContractVersion)
    {
        result.diagnostics.push_back(Error("Runtime.UI.PayloadInvalid",
            "runtime.ui-set payload is incomplete or malformed."));
        return result;
    }
    RuntimeUiSetArtifact ui;
    ui.schemaVersion = static_cast<std::uint32_t>(uiSchema);
    ui.artifactId = root["artifactId"].get<std::string>();
    ui.contentHash = root["contentHash"].get<std::string>();
    ui.sourceHash = root["sourceHash"].get<std::string>();
    ui.aggregateManifestHash = payload["aggregateManifestHash"].get<std::string>();
    ui.screenId = payload["screenId"].get<std::string>();
    const auto contentRoot = path.parent_path().parent_path();
    auto loadResources = [&](std::string_view field, bool document, bool font,
                             std::vector<RuntimeUiResource>& output)
    {
        for (const auto& item : payload[std::string(field)])
        {
            const bool fieldsValid = document
                ? (uiSchema == 1
                    ? ExactFields(item, {"documentId", "hash", "path", "sourceId"})
                    : ExactFields(item, {"documentId", "hash", "path", "sourceId",
                                        "visibility"}))
                : font ? ExactFields(item, {"family", "hash", "path", "sourceId"})
                       : ExactFields(item, {"hash", "path", "sourceId"});
            if (!fieldsValid || !NonEmptyString(item, "sourceId") ||
                !NonEmptyString(item, "path") || !IsSha256(item.value("hash", std::string{})) ||
                (document && !NonEmptyString(item, "documentId")) ||
                (font && !NonEmptyString(item, "family")))
            {
                result.diagnostics.push_back(Error("Runtime.UI.ResourceInvalid",
                    "UI resource identity, path, or hash is invalid.", std::string(field)));
                continue;
            }
            const auto resolved = contentRoot / item["path"].get<std::string>();
            if (!Contained(contentRoot, resolved) ||
                (field == "templates" && resolved.extension() != ".rml") ||
                (field == "images" && resolved.extension() != ".dds"))
            {
                result.diagnostics.push_back(Error("Runtime.UI.ResourceInvalid",
                    "UI resource path is outside the package or has an invalid extension.",
                    resolved.generic_string()));
                continue;
            }
            const auto resourceBytes = ReadFile(resolved, error);
            if (error ||
                Sha256Bytes(resourceBytes) != item["hash"].get<std::string>())
            {
                result.diagnostics.push_back(Error("Runtime.UI.ResourceHashMismatch",
                    "UI resource escaped the content root or failed hash verification.",
                    resolved.generic_string()));
                error.clear();
                continue;
            }
            RuntimeUiResource resource{item["sourceId"].get<std::string>(), resolved,
                item["hash"].get<std::string>(),
                document ? item["documentId"].get<std::string>() : std::string{},
                font ? item["family"].get<std::string>() : std::string{}};
            if (document && uiSchema == 2)
            {
                const auto& visibility = item["visibility"];
                if (!ExactFields(visibility, {"behaviorId", "entityId", "equalsAny",
                                               "stateKey", "valueType"}) ||
                    !NonEmptyString(visibility, "behaviorId") ||
                    !NonEmptyString(visibility, "entityId") ||
                    !NonEmptyString(visibility, "stateKey") ||
                    visibility.value("valueType", std::string{}) != "String" ||
                    !visibility.contains("equalsAny") ||
                    !visibility["equalsAny"].is_array() ||
                    visibility["equalsAny"].empty())
                {
                    result.diagnostics.push_back(Error(
                        "Runtime.UI.VisibilityInvalid",
                        "Typed document visibility is malformed.",
                        resource.documentId));
                    continue;
                }
                resource.visibilityBehaviorId =
                    visibility["behaviorId"].get<std::string>();
                resource.visibilityEntityId =
                    visibility["entityId"].get<std::string>();
                resource.visibilityStateKey =
                    visibility["stateKey"].get<std::string>();
                resource.visibilityValueType =
                    visibility["valueType"].get<std::string>();
                for (const auto& value : visibility["equalsAny"])
                    if (value.is_string() && !value.get<std::string>().empty())
                        resource.visibilityEqualsAny.push_back(
                            value.get<std::string>());
            }
            output.push_back(std::move(resource));
        }
    };
    loadResources("documents", true, false, ui.documents);
    loadResources("stylesheets", false, false, ui.stylesheets);
    if (payload.contains("templates")) loadResources("templates", false, false, ui.templates);
    loadResources("fonts", false, true, ui.fonts);
    if (payload.contains("images")) loadResources("images", false, false, ui.images);
    std::set<std::string> promptIdentities;
    for (const auto& item : payload["prompts"])
    {
        if (!ExactFields(item, {"actionId", "behaviorId", "elementId", "entityId",
                                "falseLabel", "stateKey", "trueLabel", "visibility"}) ||
            !NonEmptyString(item, "actionId") || !NonEmptyString(item, "behaviorId") ||
            !NonEmptyString(item, "elementId") || !NonEmptyString(item, "entityId") ||
            !NonEmptyString(item, "falseLabel") || !NonEmptyString(item, "stateKey") ||
            !NonEmptyString(item, "trueLabel") || item.value("visibility", std::string{}) != "Always")
        {
            result.diagnostics.push_back(Error("Runtime.UI.PromptInvalid",
                "UI prompt binding is incomplete or unsupported."));
            continue;
        }
        const auto identity = item["actionId"].get<std::string>() + "\x1f" +
            item["entityId"].get<std::string>() + "\x1f" + item["behaviorId"].get<std::string>();
        if (!promptIdentities.insert(identity).second)
            result.diagnostics.push_back(Error("Runtime.UI.PromptDuplicate",
                "UI prompt binding identity is duplicated.", identity));
        ui.prompts.push_back({item["actionId"].get<std::string>(),
            item["behaviorId"].get<std::string>(), item["elementId"].get<std::string>(),
            item["entityId"].get<std::string>(), item["falseLabel"].get<std::string>(),
            item["stateKey"].get<std::string>(), item["trueLabel"].get<std::string>(),
            item["visibility"].get<std::string>()});
    }
    if (uiSchema == 2)
    {
        if (payload.contains("localization"))
        {
            const auto& catalog = payload["localization"];
            const auto invalid = [&](const std::string& key) {
                result.diagnostics.push_back(Error("Runtime.UI.LocalizationInvalid",
                    "Invalid language, translation target or missing default translation.", key));
            };
            if (!ExactFields(catalog, {"defaultLanguage", "messages"}) ||
                !NonEmptyString(catalog, "defaultLanguage") || !catalog.contains("messages") ||
                !catalog["messages"].is_object() || catalog["messages"].empty())
            {
                invalid(ui.screenId);
                return result;
            }
            ui.defaultLanguage = catalog["defaultLanguage"].get<std::string>();
            for (const auto& [key, variants] : catalog["messages"].items())
            {
                const auto split = key.find('/');
                if (split == key.npos || split + 1 == key.size() || !variants.is_object() ||
                    !NonEmptyString(variants, ui.defaultLanguage) ||
                    std::none_of(ui.documents.begin(), ui.documents.end(),
                        [&](const auto& doc) { return doc.documentId == key.substr(0, split); }))
                {
                    invalid(key);
                    continue;
                }
                for (const auto& [language, text] : variants.items())
                {
                    if (language.empty() || !text.is_string() || text.get_ref<const std::string&>().empty())
                        invalid(key);
                    else ui.localizedText[key].emplace(language, text.get<std::string>());
                }
            }
        }
        for (const auto& item : payload["textBindings"])
        {
            if (!ExactFields(item, {"behaviorId", "documentId", "elementId",
                                    "entityId", "format", "stateKey", "valueType"}) ||
                !NonEmptyString(item, "behaviorId") ||
                !NonEmptyString(item, "documentId") ||
                !NonEmptyString(item, "elementId") ||
                !NonEmptyString(item, "entityId") ||
                !NonEmptyString(item, "format") ||
                !NonEmptyString(item, "stateKey") ||
                (item.value("valueType", std::string{}) != "Bool" &&
                 item.value("valueType", std::string{}) != "Int32" &&
                 item.value("valueType", std::string{}) != "Double" &&
                 item.value("valueType", std::string{}) != "String"))
            {
                result.diagnostics.push_back(Error("Runtime.UI.TextBindingInvalid",
                    "Typed text binding is malformed."));
                continue;
            }
            ui.textBindings.push_back({item["behaviorId"].get<std::string>(),
                item["documentId"].get<std::string>(),
                item["elementId"].get<std::string>(),
                item["entityId"].get<std::string>(),
                item["format"].get<std::string>(),
                item["stateKey"].get<std::string>(),
                item["valueType"].get<std::string>()});
        }
        std::set<std::pair<std::string, std::string>> targets;
        for (const auto& text : ui.textBindings) targets.emplace(text.documentId, text.elementId);
        for (const auto& item : payload["inputLabelBindings"])
        {
            if (!ExactFields(item, {"actionId", "documentId", "elementId", "format", "activateOnClick"}) ||
                (item.contains("activateOnClick") && !item["activateOnClick"].is_boolean()) ||
                !NonEmptyString(item, "actionId") ||
                !NonEmptyString(item, "documentId") ||
                !NonEmptyString(item, "elementId") ||
                !NonEmptyString(item, "format") ||
                std::none_of(ui.documents.begin(), ui.documents.end(),
                    [&](const auto& doc) { return doc.documentId == item["documentId"].get_ref<const std::string&>(); }) ||
                !targets.emplace(item["documentId"].get<std::string>(),
                                 item["elementId"].get<std::string>()).second)
            {
                result.diagnostics.push_back(Error("Runtime.UI.InputBindingInvalid",
                    "Input display-label binding is malformed."));
                continue;
            }
            ui.inputLabelBindings.push_back({item["actionId"].get<std::string>(),
                item["documentId"].get<std::string>(),
                item["elementId"].get<std::string>(),
                item["format"].get<std::string>(), item.value("activateOnClick", false)});
        }
        if (payload.contains("progressBindings"))
        {
            for (const auto& item : payload["progressBindings"])
            {
                if (!ExactFields(item, {"behaviorId", "documentId", "elementId", "entityId", "stateKey"}) ||
                    !NonEmptyString(item, "behaviorId") || !NonEmptyString(item, "documentId") ||
                    !NonEmptyString(item, "elementId") || !NonEmptyString(item, "stateKey") ||
                    !NonEmptyString(item, "entityId") || ui.textBindings.empty() ||
                    item["entityId"].get_ref<const std::string&>() != ui.textBindings.front().entityId ||
                    std::none_of(ui.documents.begin(), ui.documents.end(),
                        [&](const auto& doc) { return doc.documentId == item["documentId"].get_ref<const std::string&>(); }) ||
                    !targets.emplace(item["documentId"].get<std::string>(),
                                     item["elementId"].get<std::string>()).second)
                {
                    result.diagnostics.push_back(Error("Runtime.UI.ProgressBindingInvalid",
                        "Invalid progress source or conflicting target."));
                    continue;
                }
                ui.progressBindings.push_back({item["behaviorId"].get<std::string>(),
                    item["documentId"].get<std::string>(), item["elementId"].get<std::string>(),
                    item["entityId"].get<std::string>(), item["stateKey"].get<std::string>()});
            }
        }
    }
    if (result.diagnostics.empty()) result.value = std::move(ui);
    return result;
}

ArtifactLoadResult<RuntimeAudioSetArtifact> LoadRuntimeAudioSetArtifact(
    const std::filesystem::path& path, const ContentPack* pack)
{
    std::error_code error;
    const auto bytes = pack ? pack->Read(path, error) : ReadFile(path, error);
    if (error && pack) return ArtifactFailure<RuntimeAudioSetArtifact>(
        "Runtime.Content.ObjectInvalid", "Content.pak has a missing or damaged object.", path);
    if (error) return ArtifactFailure<RuntimeAudioSetArtifact>(
        "Runtime.Audio.ReadFailed", SagaEngine::Core::ErrorText(error), path);
    Json root;
    try { root = Json::parse(bytes); }
    catch (const Json::exception& exception)
    { return ArtifactFailure<RuntimeAudioSetArtifact>("Runtime.Audio.JsonInvalid", exception.what(), path); }
    ArtifactLoadResult<RuntimeAudioSetArtifact> result;
    if (!ValidateWrapper(root, "runtime.audio-set", result.diagnostics)) return result;
    const auto& payload = root["payload"];
    if (!ExactFields(payload, {"aggregateManifestHash", "banks", "clips", "events", "schemaVersion", "tool"}) ||
        payload.value("schemaVersion", -1) != 1 ||
        !IsSha256(payload.value("aggregateManifestHash", std::string{})) ||
        !payload.contains("banks") || !payload["banks"].is_array() || payload["banks"].empty() ||
        !payload.contains("clips") || !payload["clips"].is_array() ||
        !payload.contains("events") || !payload["events"].is_array() ||
        !payload.contains("tool") || !ExactFields(payload["tool"], {"name", "version"}) ||
        payload["tool"].value("name", std::string{}) != "sagapack")
    {
        result.diagnostics.push_back(Error("Runtime.Audio.PayloadInvalid",
            "runtime.audio-set payload is incomplete or malformed."));
        return result;
    }
    RuntimeAudioSetArtifact audio;
    audio.artifactId = root["artifactId"].get<std::string>();
    audio.contentHash = root["contentHash"].get<std::string>();
    audio.aggregateManifestHash = payload["aggregateManifestHash"].get<std::string>();
    const auto contentRoot = path.parent_path().parent_path();
    // Each file must stay inside the published content and match its hash.
    const auto verify = [&](const Json& item, bool bank) -> std::optional<std::filesystem::path>
    {
        const bool fieldsValid = bank ? ExactFields(item, {"bankId", "hash", "path"})
                                      : ExactFields(item, {"hash", "path"});
        if (!fieldsValid || !NonEmptyString(item, "path") || !IsSha256(item.value("hash", std::string{})) ||
            (bank && !NonEmptyString(item, "bankId")))
        {
            result.diagnostics.push_back(Error("Runtime.Audio.ResourceInvalid",
                "Sound bank or clip identity, path, or hash is invalid."));
            return std::nullopt;
        }
        const auto resolved = contentRoot / item["path"].get<std::string>();
        std::error_code readError;
        if (!Contained(contentRoot, resolved) ||
            Sha256Bytes(ReadFile(resolved, readError)) != item["hash"].get<std::string>() || readError)
        {
            result.diagnostics.push_back(Error("Runtime.Audio.ResourceHashMismatch",
                "A sound file is outside the package or failed hash verification.",
                resolved.generic_string()));
            return std::nullopt;
        }
        return resolved;
    };
    for (const auto& item : payload["banks"])
        if (const auto resolved = verify(item, true))
            audio.banks.push_back({item["bankId"].get<std::string>(), *resolved});
    for (const auto& item : payload["clips"])
        if (const auto resolved = verify(item, false)) audio.clips.push_back(*resolved);
    for (const auto& event : payload["events"])
    {
        if (!event.is_string() || event.get_ref<const std::string&>().empty())
        {
            result.diagnostics.push_back(Error("Runtime.Audio.EventInvalid", "Sound event names must be strings."));
            continue;
        }
        audio.events.push_back(event.get<std::string>());
    }
    if (result.diagnostics.empty()) result.value = std::move(audio);
    return result;
}

std::vector<RuntimeDiagnostic> ScriptActionBindingDispatcher::Build(
    const RuntimeSceneArtifact& scene)
{
    bindings_.clear();
    std::vector<RuntimeDiagnostic> diagnostics;
    std::set<std::string> identities;
    std::map<std::string, const RuntimeSceneEntity*> byId;
    std::map<std::string, std::pair<const RuntimeSceneEntity*, const RuntimeScriptBehavior*>> byAttachment;
    for (const auto& entity : scene.entities)
    {
        byId.emplace(entity.entityId, &entity);
        for (const auto& behavior : entity.scriptBehaviors)
            if (behavior.enabled) byAttachment.emplace(behavior.attachmentId, std::pair{&entity, &behavior});
    }
    for (const auto& entity : scene.entities)
        for (const auto& binding : entity.actionBindings)
        {
            const RuntimeSceneEntity* targetEntity = nullptr;
            if (!binding.targetAttachmentId.empty())
            {
                // The attachment named must itself be of the declared module.
                const auto found = byAttachment.find(binding.targetAttachmentId);
                if (found != byAttachment.end() &&
                    found->second.second->behaviorModuleId == binding.behaviorModuleId)
                    targetEntity = found->second.first;
            }
            else
            {
                targetEntity = &entity;
                while (!FindScriptBehavior(targetEntity->scriptBehaviors, binding.behaviorModuleId) &&
                       targetEntity->parentEntityId &&
                       byId.contains(*targetEntity->parentEntityId))
                    targetEntity = byId.at(*targetEntity->parentEntityId);
            }
            if (targetEntity == nullptr ||
                !FindScriptBehavior(targetEntity->scriptBehaviors, binding.behaviorModuleId))
            { diagnostics.push_back(Error("Runtime.Binding.BehaviorMissing", "Binding target attachment does not own the declared behavior module.", entity.entityId)); continue; }
            const auto identity = binding.inputActionId + "\x1f" + targetEntity->entityId + "\x1f" +
                binding.behaviorModuleId + "\x1f" + binding.namedActionId;
            if (!identities.insert(identity).second)
            { diagnostics.push_back(Error("Runtime.Binding.Duplicate", "Runtime action binding identity is duplicated.", identity)); continue; }
            bindings_[binding.inputActionId].push_back({targetEntity->entityId,
                binding.behaviorModuleId, binding.namedActionId});
        }
    return diagnostics;
}

std::vector<RuntimeDiagnostic> ScriptEventBindingDispatcher::Build(
    const RuntimeSceneArtifact& scene)
{
    bindings_.clear();
    dispatchCount_ = 0;
    std::vector<RuntimeDiagnostic> diagnostics;
    std::map<std::string, const RuntimeSceneEntity*> byId;
    for (const auto& entity : scene.entities) byId.emplace(entity.entityId, &entity);
    std::set<std::string> identities;
    for (const auto& owner : scene.entities)
        for (const auto& binding : owner.eventBindings)
        {
            const auto target = byId.find(binding.targetEntityId);
            const auto* behavior = target == byId.end() ? nullptr
                : FindScriptBehavior(target->second->scriptBehaviors, binding.behaviorModuleId);
            if (behavior == nullptr ||
                (!binding.targetAttachmentId.empty() && behavior->attachmentId != binding.targetAttachmentId))
            {
                diagnostics.push_back(Error("Runtime.EventBinding.BehaviorMissing",
                    "Event target does not own the declared behavior.",
                    binding.targetEntityId));
                continue;
            }
            const auto identity = binding.eventType + "\x1f" + binding.sourceEntityId +
                "\x1f" + binding.targetEntityId + "\x1f" + binding.namedActionId;
            if (!identities.insert(identity).second)
            {
                diagnostics.push_back(Error("Runtime.EventBinding.Duplicate",
                    "Runtime event binding identity is duplicated.", identity));
                continue;
            }
            bindings_[{binding.eventType, binding.sourceEntityId}].push_back(
                {binding.targetEntityId, binding.behaviorModuleId, binding.namedActionId});
        }
    return diagnostics;
}

std::vector<RuntimeDiagnostic> ScriptEventBindingDispatcher::Dispatch(
    const std::string_view eventType, const std::string_view sourceEntityId)
{
    std::vector<RuntimeDiagnostic> diagnostics;
    const auto found =
        bindings_.find({std::string(eventType), std::string(sourceEntityId)});
    if (found == bindings_.end()) return diagnostics;
    for (const auto& binding : found->second)
        if (!target_.InvokeNamedAction(binding.behaviorModuleId,
                                      binding.namedActionId,
                                      binding.targetEntityId))
            diagnostics.push_back(Error("Runtime.EventBinding.InvocationFailed",
                "Validated script event invocation failed.",
                binding.behaviorModuleId + "." + binding.namedActionId));
        else ++dispatchCount_;
    return diagnostics;
}

std::size_t ScriptEventBindingDispatcher::BindingCount() const noexcept
{
    std::size_t count = 0;
    for (const auto& [_, bindings] : bindings_) count += bindings.size();
    return count;
}

std::vector<RuntimeDiagnostic> ScriptActionBindingDispatcher::Dispatch(
    std::string_view inputActionId)
{
    std::vector<RuntimeDiagnostic> diagnostics;
    const auto iterator = bindings_.find(std::string(inputActionId));
    // A key with no named action bound is not an error: scripts may poll it
    // (Input.IsHeld for movement) or the game may not use it at all.
    if (iterator == bindings_.end()) return diagnostics;
    for (const auto& binding : iterator->second)
        if (!target_.InvokeNamedAction(binding.behaviorModuleId, binding.namedActionId, binding.entityId))
            diagnostics.push_back(Error("Runtime.Binding.InvocationFailed", "Validated named action invocation failed.",
                binding.behaviorModuleId + "." + binding.namedActionId));
        else ++dispatchCount_;
    return diagnostics;
}

} // namespace SagaRuntime::Play
