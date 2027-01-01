// SPDX-License-Identifier: MPL-2.0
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

namespace
{

bool ArtifactValid(const ArtifactIdentity& value)
{ return !value.logicalId.empty() && IsSha256(value.hash); }

Json ArtifactJson(const ArtifactIdentity& value)
{ return {{"hash", value.hash}, {"logicalId", value.logicalId}}; }

ArtifactIdentity ParseArtifact(const Json& parent, std::string_view name,
                               std::vector<RuntimeDiagnostic>& diagnostics)
{
    const auto iterator = parent.find(std::string(name));
    if (iterator == parent.end() || !ExactFields(*iterator, {"hash", "logicalId"}) ||
        !NonEmptyString(*iterator, "logicalId") || !NonEmptyString(*iterator, "hash"))
    {
        diagnostics.push_back(Error("Runtime.Launch.ArtifactInvalid",
            "Artifact identity requires only logicalId and SHA-256 hash.", std::string(name)));
        return {};
    }
    ArtifactIdentity result{iterator->at("logicalId").get<std::string>(),
                            iterator->at("hash").get<std::string>()};
    if (!ArtifactValid(result)) diagnostics.push_back(Error("Runtime.Launch.ArtifactInvalid",
        "Artifact identity or hash is malformed.", std::string(name)));
    return result;
}

/// Reads the scenes the game can switch to. A launch from before scenes could
/// be switched has neither field; a list of other scenes needs sceneName too.
void ParseOtherScenes(const Json& root, CanonicalRuntimeLaunchManifest& manifest,
                      std::vector<RuntimeDiagnostic>& diagnostics)
{
    const bool hasName = root.contains("sceneName");
    const bool hasScenes = root.contains("otherScenes");
    if (!hasName && !hasScenes) return;
    if (!NonEmptyString(root, "sceneName") || (hasScenes &&
        (!root["otherScenes"].is_array() || root["otherScenes"].empty())))
    {
        diagnostics.push_back(Error("Runtime.Launch.SceneListInvalid",
            "A launch with several scenes requires sceneName and a non-empty otherScenes list."));
        return;
    }
    manifest.sceneName = root["sceneName"].get<std::string>();
    if (!hasScenes) return;
    std::set<std::string> ids{manifest.scene.logicalId};
    for (const auto& entry : root["otherScenes"])
    {
        if (!ExactFields(entry, {"hash", "logicalId", "name"}) ||
            !NonEmptyString(entry, "hash") || !NonEmptyString(entry, "logicalId") ||
            !NonEmptyString(entry, "name") ||
            !IsSha256(entry["hash"].get_ref<const std::string&>()))
        {
            diagnostics.push_back(Error("Runtime.Launch.SceneListInvalid",
                "Each other scene requires only logicalId, name, and SHA-256 hash."));
            continue;
        }
        LaunchSceneIdentity scene{{entry["logicalId"].get<std::string>(),
            entry["hash"].get<std::string>()}, entry["name"].get<std::string>()};
        if (!ids.insert(scene.artifact.logicalId).second)
            diagnostics.push_back(Error("Runtime.Launch.SceneDuplicate",
                "A scene is listed more than once.", scene.artifact.logicalId));
        manifest.otherScenes.push_back(std::move(scene));
    }
}

constexpr std::pair<GameScreenScaling, std::string_view> kScalingNames[] = {
    {GameScreenScaling::Fill, "fill"}, {GameScreenScaling::KeepAspect, "keepAspect"}};
constexpr std::pair<GameWindowMode, std::string_view> kWindowNames[] = {
    {GameWindowMode::Windowed, "windowed"}, {GameWindowMode::Fullscreen, "fullscreen"}};

Json ScreenJson(const GameScreenSettings& screen)
{
    return {{"height", screen.height}, {"resizable", screen.resizable},
            {"scaling", std::string(GameScreenScalingName(screen.scaling))},
            {"width", screen.width}, {"window", std::string(GameWindowModeName(screen.window))}};
}

std::optional<GameScreenSettings> ScreenFromJson(const Json& value, std::string& problem)
{
    if (!ExactFields(value, {"height", "resizable", "scaling", "width", "window"}))
    {
        problem = value.is_object()
            ? "The screen settings have a field Saga doesn't know."
            : "The screen settings must be an object.";
        return std::nullopt;
    }
    GameScreenSettings screen;
    const std::pair<const char*, std::uint32_t*> sizes[] = {
        {"width", &screen.width}, {"height", &screen.height}};
    for (const auto& [name, size] : sizes)
    {
        const auto found = value.find(name);
        if (found == value.end()) continue;
        if (!found->is_number_integer() ||
            found->get<std::int64_t>() < GameScreenSettings::kMinimumSize ||
            found->get<std::int64_t>() > GameScreenSettings::kMaximumSize)
        {
            problem = "The game's " + std::string(name) + " must be a whole number of pixels from " +
                std::to_string(GameScreenSettings::kMinimumSize) + " to " +
                std::to_string(GameScreenSettings::kMaximumSize) + ".";
            return std::nullopt;
        }
        *size = static_cast<std::uint32_t>(found->get<std::int64_t>());
    }
    if (const auto found = value.find("scaling"); found != value.end())
    {
        const auto* name = found->is_string() ? &found->get_ref<const std::string&>() : nullptr;
        const auto match = std::find_if(std::begin(kScalingNames), std::end(kScalingNames),
            [name](const auto& entry) { return name && entry.second == *name; });
        if (match == std::end(kScalingNames))
        {
            problem = "The screen's scaling must be \"fill\" or \"keepAspect\".";
            return std::nullopt;
        }
        screen.scaling = match->first;
    }
    if (const auto found = value.find("window"); found != value.end())
    {
        const auto* name = found->is_string() ? &found->get_ref<const std::string&>() : nullptr;
        const auto match = std::find_if(std::begin(kWindowNames), std::end(kWindowNames),
            [name](const auto& entry) { return name && entry.second == *name; });
        if (match == std::end(kWindowNames))
        {
            problem = "The screen's window must be \"windowed\" or \"fullscreen\".";
            return std::nullopt;
        }
        screen.window = match->first;
    }
    if (const auto found = value.find("resizable"); found != value.end())
    {
        if (!found->is_boolean())
        {
            problem = "The screen's resizable setting must be true or false.";
            return std::nullopt;
        }
        screen.resizable = found->get<bool>();
    }
    return screen;
}

} // namespace

std::optional<RuntimeFoldlight> ParseFoldlight(std::string_view json, bool twoDimensional)
{
    return ReadFoldlight(Json::parse(json, nullptr, false), twoDimensional);
}

bool IsSha256(std::string_view value) noexcept
{
    return value.size() == 71 && value.starts_with("sha256:") &&
        std::all_of(value.begin() + 7, value.end(), [](unsigned char character)
        { return (character >= '0' && character <= '9') ||
                 (character >= 'a' && character <= 'f'); });
}

std::string Sha256Bytes(std::string_view bytes)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int length = 0;
    if (EVP_Digest(bytes.data(), bytes.size(), digest.data(), &length, EVP_sha256(), nullptr) != 1)
        return {};
    std::ostringstream output;
    output << "sha256:" << std::hex << std::setfill('0');
    for (unsigned int index = 0; index < length; ++index)
        output << std::setw(2) << static_cast<unsigned int>(digest[index]);
    return output.str();
}

std::string_view GameScreenScalingName(const GameScreenScaling scaling) noexcept
{
    for (const auto& [value, name] : kScalingNames)
        if (value == scaling) return name;
    return "fill";
}

std::string_view GameWindowModeName(const GameWindowMode mode) noexcept
{
    for (const auto& [value, name] : kWindowNames)
        if (value == mode) return name;
    return "windowed";
}

std::optional<GameScreenSettings> ParseGameScreenSettings(std::string_view json, std::string& problem)
{
    problem.clear();
    const auto value = Json::parse(json, nullptr, false);
    if (value.is_discarded())
    {
        problem = "The screen settings are not valid JSON.";
        return std::nullopt;
    }
    return ScreenFromJson(value, problem);
}

std::string GameScreenSettingsJson(const GameScreenSettings& settings)
{
    return ScreenJson(settings).dump();
}

std::string SerializeCanonical(const CanonicalRuntimeLaunchManifest& manifest)
{
    Json root = {
        {"artifacts", {
            {"behaviors", ArtifactJson(manifest.behaviors)},
            {"capabilities", ArtifactJson(manifest.capabilities)},
            {"namedActions", ArtifactJson(manifest.namedActions)},
            {"packageGeneration", ArtifactJson(manifest.packageGeneration)},
            {"scene", ArtifactJson(manifest.scene)},
            {"scriptAssembly", ArtifactJson(manifest.scriptAssembly)},
            {"scriptAssemblyManifest", ArtifactJson(manifest.scriptAssemblyManifest)},
            {"scriptReferenceManifest", ArtifactJson(manifest.scriptReferenceManifest)},
            {"scriptRuntimeConfig", ArtifactJson(manifest.scriptRuntimeConfig)},
        }},
        {"playSessionId", manifest.playSessionId},
        {"packageGraphHash", manifest.packageGraphHash},
        {"projectHash", manifest.projectHash},
        {"projectId", manifest.projectId},
        {"requiredRuntimeCapabilities", manifest.requiredRuntimeCapabilities},
        {"runtimeBridge", {
            {"abi", manifest.runtimeBridge.abi},
            {"assemblyHash", manifest.runtimeBridge.assemblyHash},
            {"logicalReferenceId", manifest.runtimeBridge.logicalReferenceId},
            {"runtimeCompatibility", manifest.runtimeBridge.runtimeCompatibility},
            {"targetFramework", manifest.runtimeBridge.targetFramework},
            {"trust", manifest.runtimeBridge.trust},
        }},
        {"runtimeProfile", manifest.runtimeProfile},
        {"schemaVersion", manifest.schemaVersion},
        {"scriptSourceRevision", manifest.scriptSourceRevision},
        {"scriptSourceSetHash", manifest.scriptSourceSetHash},
        {"toolVersions", manifest.toolVersions},
    };
    auto capabilities = manifest.requiredRuntimeCapabilities;
    std::sort(capabilities.begin(), capabilities.end());
    capabilities.erase(std::unique(capabilities.begin(), capabilities.end()), capabilities.end());
    root["requiredRuntimeCapabilities"] = capabilities;
    // A project without input maps or UI documents launches without them.
    if (!manifest.input.logicalId.empty())
        root["artifacts"]["input"] = ArtifactJson(manifest.input);
    if (manifest.schemaVersion >= 2 && !manifest.uiSet.logicalId.empty())
        root["artifacts"]["uiSet"] = ArtifactJson(manifest.uiSet);
    // A game without sound banks keeps the bytes it had before sound existed.
    if (!manifest.audioSet.logicalId.empty())
        root["artifacts"]["audioSet"] = ArtifactJson(manifest.audioSet);
    if (manifest.schemaVersion >= 3)
    {
        root["artifacts"]["behaviorModules"] = ArtifactJson(manifest.behaviorModules);
        root["artifacts"]["behaviorArtifacts"] = ArtifactJson(manifest.behaviorArtifacts);
    }
    if (manifest.schemaVersion == 4) root["artifacts"]["apiOperations"] = ArtifactJson(manifest.apiOperations);
    if (!manifest.sceneName.empty()) root["sceneName"] = manifest.sceneName;
    if (manifest.screen) root["screen"] = ScreenJson(*manifest.screen);
    if (!manifest.otherScenes.empty())
    {
        auto scenes = manifest.otherScenes;
        std::sort(scenes.begin(), scenes.end(), [](const auto& left, const auto& right)
        { return left.artifact.logicalId < right.artifact.logicalId; });
        root["otherScenes"] = Json::array();
        for (const auto& scene : scenes)
        {
            auto entry = ArtifactJson(scene.artifact);
            entry["name"] = scene.name;
            root["otherScenes"].push_back(std::move(entry));
        }
    }
    return Canonical(root);
}

CanonicalManifestResult ParseCanonicalManifest(std::string_view bytes,
                                                std::string_view expectedHash)
{
    CanonicalManifestResult result;
    result.hash = Sha256Bytes(bytes);
    if (!expectedHash.empty() && (!IsSha256(expectedHash) || result.hash != expectedHash))
        result.diagnostics.push_back(Error("Runtime.Launch.ManifestHashMismatch",
            "Canonical launch manifest bytes do not match the expected hash."));
    Json root;
    try { root = Json::parse(bytes); }
    catch (const Json::exception& error)
    {
        result.diagnostics.push_back(Error("Runtime.Launch.ManifestJsonInvalid", error.what()));
        return result;
    }
    const auto schemaVersion = root.value("schemaVersion", -1);
    if (!ExactFields(root, {"artifacts", "otherScenes", "packageGraphHash", "playSessionId", "projectHash",
                            "projectId", "sceneName",
                            "requiredRuntimeCapabilities", "runtimeBridge", "runtimeProfile",
                            "schemaVersion", "screen", "scriptSourceRevision", "scriptSourceSetHash",
                            "toolVersions"}) ||
        (schemaVersion != 1 && schemaVersion != 2 && schemaVersion != 3 && schemaVersion != 4) ||
        !NonEmptyString(root, "projectId") || !NonEmptyString(root, "playSessionId") ||
        !IsSha256(root.value("projectHash", std::string{})) ||
        !IsSha256(root.value("packageGraphHash", std::string{})) ||
        !IsSha256(root.value("scriptSourceRevision", std::string{})) ||
        !IsSha256(root.value("scriptSourceSetHash", std::string{})) ||
        root.value("runtimeProfile", std::string{}) != "Client" ||
        !root.contains("artifacts") || !root["artifacts"].is_object() ||
        !root.contains("runtimeBridge") || !root["runtimeBridge"].is_object() ||
        !root.contains("requiredRuntimeCapabilities") || !root["requiredRuntimeCapabilities"].is_array() ||
        !root.contains("toolVersions") || !root["toolVersions"].is_object())
    {
        result.diagnostics.push_back(Error("Runtime.Launch.ManifestSchemaInvalid",
            "Canonical runtime launch manifest schema version 1, 2, 3, or 4 is required."));
        return result;
    }
    CanonicalRuntimeLaunchManifest manifest;
    manifest.schemaVersion = static_cast<std::uint32_t>(schemaVersion);
    manifest.projectId = root["projectId"].get<std::string>();
    manifest.projectHash = root["projectHash"].get<std::string>();
    manifest.packageGraphHash = root["packageGraphHash"].get<std::string>();
    manifest.scriptSourceRevision = root["scriptSourceRevision"].get<std::string>();
    manifest.scriptSourceSetHash = root["scriptSourceSetHash"].get<std::string>();
    manifest.playSessionId = root["playSessionId"].get<std::string>();
    manifest.runtimeProfile = root["runtimeProfile"].get<std::string>();
    const auto& artifacts = root["artifacts"];
    const bool artifactFieldsValid = schemaVersion == 1
        ? ExactFields(artifacts, {"audioSet", "behaviors", "capabilities", "input", "namedActions", "packageGeneration",
                                 "scene", "scriptAssembly", "scriptAssemblyManifest", "scriptReferenceManifest", "scriptRuntimeConfig"})
        : schemaVersion == 2
        ? ExactFields(artifacts, {"audioSet", "behaviors", "capabilities", "input", "namedActions", "packageGeneration",
                                 "scene", "scriptAssembly", "scriptAssemblyManifest", "scriptReferenceManifest", "scriptRuntimeConfig", "uiSet"})
        : schemaVersion == 3
        ? ExactFields(artifacts, {"audioSet", "behaviorArtifacts", "behaviorModules", "behaviors", "capabilities", "input",
                                 "namedActions", "packageGeneration", "scene", "scriptAssembly", "scriptAssemblyManifest", "scriptReferenceManifest", "scriptRuntimeConfig", "uiSet"})
        : ExactFields(artifacts, {"apiOperations", "audioSet", "behaviorArtifacts", "behaviorModules", "behaviors", "capabilities",
                                 "input", "namedActions", "packageGeneration", "scene", "scriptAssembly", "scriptAssemblyManifest", "scriptReferenceManifest", "scriptRuntimeConfig", "uiSet"});
    if (!artifactFieldsValid)
        result.diagnostics.push_back(Error("Runtime.Launch.ArtifactSetInvalid",
            "The canonical artifact set is incomplete or contains unknown fields."));
    manifest.behaviors = ParseArtifact(artifacts, "behaviors", result.diagnostics);
    if (schemaVersion >= 3)
    {
        manifest.behaviorModules = ParseArtifact(
            artifacts, "behaviorModules", result.diagnostics);
        manifest.behaviorArtifacts = ParseArtifact(
            artifacts, "behaviorArtifacts", result.diagnostics);
    }
    if (schemaVersion == 4) manifest.apiOperations = ParseArtifact(artifacts, "apiOperations", result.diagnostics);
    manifest.capabilities = ParseArtifact(artifacts, "capabilities", result.diagnostics);
    if (artifacts.contains("input"))
        manifest.input = ParseArtifact(artifacts, "input", result.diagnostics);
    if (schemaVersion >= 2 && artifacts.contains("uiSet"))
        manifest.uiSet = ParseArtifact(artifacts, "uiSet", result.diagnostics);
    if (artifacts.contains("audioSet"))
        manifest.audioSet = ParseArtifact(artifacts, "audioSet", result.diagnostics);
    manifest.namedActions = ParseArtifact(artifacts, "namedActions", result.diagnostics);
    manifest.packageGeneration = ParseArtifact(artifacts, "packageGeneration", result.diagnostics);
    manifest.scene = ParseArtifact(artifacts, "scene", result.diagnostics);
    ParseOtherScenes(root, manifest, result.diagnostics);
    if (const auto screen = root.find("screen"); screen != root.end())
    {
        std::string problem;
        manifest.screen = ScreenFromJson(*screen, problem);
        if (!manifest.screen)
            result.diagnostics.push_back(Error("Runtime.Launch.ScreenInvalid", problem, "screen"));
    }
    manifest.scriptAssembly = ParseArtifact(artifacts, "scriptAssembly", result.diagnostics);
    manifest.scriptAssemblyManifest = ParseArtifact(
        artifacts, "scriptAssemblyManifest", result.diagnostics);
    manifest.scriptReferenceManifest = ParseArtifact(
        artifacts, "scriptReferenceManifest", result.diagnostics);
    manifest.scriptRuntimeConfig = ParseArtifact(
        artifacts, "scriptRuntimeConfig", result.diagnostics);
    const auto& bridge = root["runtimeBridge"];
    if (!ExactFields(bridge, {"abi", "assemblyHash", "logicalReferenceId",
                              "runtimeCompatibility", "targetFramework", "trust"}) ||
        !NonEmptyString(bridge, "abi") || !NonEmptyString(bridge, "logicalReferenceId") ||
        !NonEmptyString(bridge, "targetFramework") || !NonEmptyString(bridge, "runtimeCompatibility") ||
        bridge.value("abi", std::string{}) != "NativeCallbackTable.v20+NamedAction.v1" ||
        bridge.value("targetFramework", std::string{}) != "net10.0" ||
        bridge.value("runtimeCompatibility", std::string{}) != kContentContractVersion ||
        bridge.value("trust", std::string{}) != "TrustedEngineDistribution" ||
        !IsSha256(bridge.value("assemblyHash", std::string{})))
    {
        const auto built = bridge.is_object() ? bridge.value("runtimeCompatibility", std::string{}) : std::string{};
        if (!built.empty() && built != kContentContractVersion)
            result.diagnostics.push_back(Error("Runtime.Launch.ContentVersionMismatch",
                "The game was built for content version " + built + ", but this game player reads " +
                std::string(kContentContractVersion) + ". Play again from the editor of this engine "
                "so it builds the game with its own tools."));
        else result.diagnostics.push_back(Error("Runtime.Launch.RuntimeBridgeInvalid",
            "RuntimeBridge identity, ABI, compatibility, trust, or binary hash is invalid."));
    }
    else manifest.runtimeBridge = {bridge["logicalReferenceId"].get<std::string>(),
        bridge["assemblyHash"].get<std::string>(), bridge["abi"].get<std::string>(),
        bridge["targetFramework"].get<std::string>(), bridge["runtimeCompatibility"].get<std::string>(),
        bridge["trust"].get<std::string>()};
    for (const auto& capability : root["requiredRuntimeCapabilities"])
        if (capability.is_string() && !capability.get_ref<const std::string&>().empty())
            manifest.requiredRuntimeCapabilities.push_back(capability.get<std::string>());
        else result.diagnostics.push_back(Error("Runtime.Launch.CapabilityInvalid",
            "Required runtime capabilities must be non-empty strings."));
    for (const auto& [name, version] : root["toolVersions"].items())
        if (version.is_string() && !name.empty() && !version.get_ref<const std::string&>().empty())
            manifest.toolVersions.emplace(name, version.get<std::string>());
        else result.diagnostics.push_back(Error("Runtime.Launch.ToolVersionInvalid",
            "Tool version entries must be non-empty strings.", name));
    result.canonicalBytes = SerializeCanonical(manifest);
    if (result.canonicalBytes != bytes)
        result.diagnostics.push_back(Error("Runtime.Launch.ManifestNotCanonical",
            "Runtime launch manifest must use canonical UTF-8/LF JSON bytes."));
    if (result.diagnostics.empty()) result.manifest = std::move(manifest);
    return result;
}

std::string SerializeRuntimeStartupReadyV1(const RuntimeStartupReadyV1& ready)
{
    return Canonical({{"canonicalLaunchManifestHash", ready.canonicalLaunchManifestHash},
        {"playSessionId", ready.playSessionId}, {"schemaVersion", ready.schemaVersion},
        {"status", ready.status}});
}

RuntimeStartupReadyParseResult ParseRuntimeStartupReadyV1(
    std::string_view bytes, std::string_view expectedPlaySessionId,
    std::string_view expectedCanonicalManifestHash)
{
    RuntimeStartupReadyParseResult parsed;
    Json root;
    try { root = Json::parse(bytes); }
    catch (const Json::exception& error)
    {
        parsed.diagnostics.push_back(Error("Runtime.StartupReady.JsonInvalid", error.what()));
        return parsed;
    }
    if (!ExactFields(root, {"canonicalLaunchManifestHash", "playSessionId",
                            "schemaVersion", "status"}) ||
        !root.contains("schemaVersion") || !root["schemaVersion"].is_number_integer() ||
        root["schemaVersion"] != 1 || !NonEmptyString(root, "playSessionId") ||
        !NonEmptyString(root, "canonicalLaunchManifestHash") ||
        !root.contains("status") || root["status"] != "Ready" ||
        !IsSha256(root.value("canonicalLaunchManifestHash", std::string{})))
    {
        parsed.diagnostics.push_back(Error("Runtime.StartupReady.SchemaInvalid",
            "Startup-ready transport must satisfy the complete schema-version-1 contract."));
        return parsed;
    }
    RuntimeStartupReadyV1 ready;
    ready.playSessionId = root["playSessionId"].get<std::string>();
    ready.canonicalLaunchManifestHash = root["canonicalLaunchManifestHash"].get<std::string>();
    ready.status = root["status"].get<std::string>();
    if (!expectedPlaySessionId.empty() && ready.playSessionId != expectedPlaySessionId)
        parsed.diagnostics.push_back(Error("Runtime.StartupReady.PlaySessionMismatch",
            "Startup-ready record belongs to a different play session.", ready.playSessionId));
    if (!expectedCanonicalManifestHash.empty() &&
        ready.canonicalLaunchManifestHash != expectedCanonicalManifestHash)
        parsed.diagnostics.push_back(Error("Runtime.StartupReady.ManifestHashMismatch",
            "Startup-ready record belongs to a different canonical launch manifest."));
    if (parsed.diagnostics.empty()) parsed.ready = std::move(ready);
    return parsed;
}
std::filesystem::path PlayWarningsPathFor(const std::filesystem::path& resultPath)
{
    constexpr std::string_view result = "runtime-result-v1";
    auto stem = resultPath.stem().string();
    // A player window's result is "runtime-result-v1.player-2.json".
    const auto tag = stem.rfind(result, 0) == 0 ? stem.substr(result.size()) : "." + stem;
    return resultPath.parent_path() / ("play-warnings-v1" + tag + ".jsonl");
}

std::string SerializePlayWarningLine(const RuntimeDiagnostic& warning)
{
    // One line each: dump() escapes the newlines a message may hold.
    // A behavior's message may hold any bytes; a broken one is replaced, not thrown.
    return nlohmann::json{{"code", warning.code}, {"message", warning.message},
                          {"subject", warning.subject}}
               .dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
}

std::vector<RuntimeDiagnostic> ParsePlayWarningLines(std::string_view text, std::size_t* consumed)
{
    std::vector<RuntimeDiagnostic> warnings;
    std::size_t start = 0;
    for (auto end = text.find('\n'); end != std::string_view::npos; end = text.find('\n', start))
    {
        const auto line = text.substr(start, end - start);
        start = end + 1;
        const auto parsed = nlohmann::json::parse(line, nullptr, false);
        if (!parsed.is_object() || !parsed.contains("code") || !parsed["code"].is_string() ||
            !parsed.contains("message") || !parsed["message"].is_string())
            continue;
        warnings.push_back({parsed["code"].get<std::string>(), parsed["message"].get<std::string>(),
            parsed.value("subject", std::string{})});
    }
    if (consumed) *consumed = start;
    return warnings;
}

RuntimeResultParseResult ParseRuntimeResultV1(std::string_view bytes,
    std::string_view expectedPlaySessionId, std::string_view expectedCanonicalManifestHash)
{
    RuntimeResultParseResult parsed;
    Json root;
    try { root = Json::parse(bytes); }
    catch (const Json::exception& error)
    {
        parsed.diagnostics.push_back(Error("Runtime.Result.JsonInvalid", error.what()));
        return parsed;
    }
    if (!ExactFields(root, {"canonicalGameplayState", "canonicalGameplayStateHash",
            "canonicalLaunchManifestHash", "crashArtifactPath",
            "exitClassification", "exitCode", "framesExecuted", "interactionActionCount",
            "logPath", "observedState", "playSessionId", "runtimeDiagnostics",
            "schemaVersion", "shutdownClassification", "startupDiagnostics", "status"}) ||
        root.value("schemaVersion", -1) != 1 || !NonEmptyString(root, "playSessionId") ||
        !NonEmptyString(root, "canonicalLaunchManifestHash") || !NonEmptyString(root, "status") ||
        !NonEmptyString(root, "exitClassification") || !NonEmptyString(root, "shutdownClassification") ||
        !root.contains("exitCode") || !root["exitCode"].is_number_integer() ||
        !root.contains("framesExecuted") || !root["framesExecuted"].is_number_unsigned() ||
        !root.contains("interactionActionCount") || !root["interactionActionCount"].is_number_unsigned() ||
        !root.contains("canonicalGameplayState") || !root["canonicalGameplayState"].is_string() ||
        !IsSha256(root.value("canonicalGameplayStateHash", std::string{})) ||
        !root.contains("observedState") || !root["observedState"].is_object() ||
        !root.contains("startupDiagnostics") || !root["startupDiagnostics"].is_array() ||
        !root.contains("runtimeDiagnostics") || !root["runtimeDiagnostics"].is_array() ||
        !IsSha256(root.value("canonicalLaunchManifestHash", std::string{})))
    {
        parsed.diagnostics.push_back(Error("Runtime.Result.SchemaInvalid",
            "Runtime result must satisfy the complete schema-version-1 contract."));
        return parsed;
    }
    const auto gameplay = ParseCanonicalGameplayState(root["canonicalGameplayState"].get_ref<const std::string&>(),
        root.value("canonicalGameplayStateHash", std::string{}));
    if (!gameplay.Valid())
    {
        parsed.diagnostics.push_back(Error("Runtime.Result.GameplayStateInvalid",
            gameplay.diagnostics.empty() ? "Canonical gameplay state is invalid." :
                                           gameplay.diagnostics.front().message));
        return parsed;
    }
    if (root["status"] == "Succeeded" && (!gameplay.state->scenarioIdentity ||
        !gameplay.state->packageGenerationId || !gameplay.state->packageGenerationHash ||
        !gameplay.state->packageGraphHash || !gameplay.state->activeImplementationIdentity))
    { parsed.diagnostics.push_back(Error("Runtime.Result.GameplayIdentityMissing",
        "Successful runtime results require complete gameplay identities.")); return parsed; }
    RuntimeResultV1 result;
    result.playSessionId = root["playSessionId"].get<std::string>(); result.status = root["status"].get<std::string>();
    result.canonicalLaunchManifestHash = root["canonicalLaunchManifestHash"].get<std::string>();
    result.exitClassification = root["exitClassification"].get<std::string>(); result.exitCode = root["exitCode"].get<int>();
    result.shutdownClassification = root["shutdownClassification"].get<std::string>();
    result.framesExecuted = root["framesExecuted"].get<std::uint64_t>(); result.interactionActionCount = root["interactionActionCount"].get<std::uint64_t>();
    result.canonicalGameplayStateJson = gameplay.canonicalBytes; result.canonicalGameplayStateHash = root["canonicalGameplayStateHash"].get<std::string>();
    result.observedStateCanonicalJson = Canonical(root["observedState"]);
    if (root["logPath"].is_string()) result.logPath = root["logPath"].get<std::string>();
    else if (!root["logPath"].is_null()) parsed.diagnostics.push_back(Error(
        "Runtime.Result.LogPathInvalid", "logPath must be a string or null."));
    if (root["crashArtifactPath"].is_string())
        result.crashArtifactPath = root["crashArtifactPath"].get<std::string>();
    else if (!root["crashArtifactPath"].is_null()) parsed.diagnostics.push_back(Error(
        "Runtime.Result.CrashPathInvalid", "crashArtifactPath must be a string or null."));
    auto diagnostics = [&](std::string_view field, std::vector<RuntimeDiagnostic>& output)
    {
        for (const auto& item : root[std::string(field)])
        {
            if (!ExactFields(item, {"code", "message", "subject"}) ||
                !NonEmptyString(item, "code") || !NonEmptyString(item, "message") ||
                !item.contains("subject") || !item["subject"].is_string())
            {
                parsed.diagnostics.push_back(Error("Runtime.Result.DiagnosticInvalid",
                    "Runtime diagnostics require code, message, and subject.", std::string(field)));
                return;
            }
            output.push_back({item["code"].get<std::string>(), item["message"].get<std::string>(),
                              item["subject"].get<std::string>()});
        }
    };
    diagnostics("startupDiagnostics", result.startupDiagnostics);
    diagnostics("runtimeDiagnostics", result.runtimeDiagnostics);
    if (result.status != "Succeeded" && result.status != "Failed")
        parsed.diagnostics.push_back(Error("Runtime.Result.StatusInvalid", "Runtime result status must be Succeeded or Failed."));
    static const std::set<std::string> exitClassifications = {"ActionBindingFailure",
        "ActionDispatchFailure", "ArtifactFailure", "Completed", "DependencyFailure",
        "GracefulStop", "LaunchValidationFailure", "ObservedStateMismatch", "RendererFailure",
        "ScriptLifecycleFailure", "ScriptLoadFailure"};
    static const std::set<std::string> shutdownClassifications = {"Clean", "GracefulStop", "StartupFailure"};
    if (!exitClassifications.contains(result.exitClassification))
        parsed.diagnostics.push_back(Error("Runtime.Result.ExitClassificationInvalid", "Runtime result exit classification is unsupported."));
    if (!shutdownClassifications.contains(result.shutdownClassification))
        parsed.diagnostics.push_back(Error("Runtime.Result.ShutdownClassificationInvalid", "Runtime result shutdown classification is unsupported."));
    if (result.status == "Succeeded" && result.exitCode != 0)
        parsed.diagnostics.push_back(Error("Runtime.Result.StatusExitMismatch", "A successful runtime result requires exitCode zero."));
    if (!expectedPlaySessionId.empty() && result.playSessionId != expectedPlaySessionId)
        parsed.diagnostics.push_back(Error("Runtime.Result.PlaySessionMismatch", "Runtime result belongs to a different play session.", result.playSessionId));
    if (!expectedCanonicalManifestHash.empty() &&
        result.canonicalLaunchManifestHash != expectedCanonicalManifestHash)
        parsed.diagnostics.push_back(Error("Runtime.Result.ManifestHashMismatch", "Runtime result belongs to a different canonical launch manifest."));
    if (parsed.diagnostics.empty()) parsed.result = std::move(result);
    return parsed;
}

std::vector<RuntimeDiagnostic> ValidateLocalEnvelope(
    const ResolvedLocalLaunchEnvelope& envelope,
    const std::vector<std::filesystem::path>& approvedRoots)
{
    std::vector<RuntimeDiagnostic> diagnostics;
    if (envelope.schemaVersion != 1 || envelope.playSessionId.empty() ||
        !IsSha256(envelope.canonicalManifestHash))
        diagnostics.push_back(Error("Runtime.Envelope.SchemaInvalid",
            "Local launch envelope schema, session, and manifest hash are required."));
    auto approved = [&](const std::filesystem::path& path)
    {
        return !path.empty() && std::any_of(approvedRoots.begin(), approvedRoots.end(),
            [&](const auto& root) { return Contained(root, path); });
    };
    const std::vector<std::pair<std::string, std::filesystem::path>> paths = {
        {"canonicalManifest", envelope.canonicalManifestPath}, {"runtimeExecutable", envelope.runtimeExecutable},
        {"workingDirectory", envelope.workingDirectory}, {"result", envelope.resultPath},
        {"log", envelope.logPath}, {"stop", envelope.stopPath},
        {"startupReady", envelope.startupReadyPath}};
    for (const auto& [name, path] : paths)
        if (!approved(path)) diagnostics.push_back(Error("Runtime.Envelope.PathEscaped",
            "Resolved local path is outside approved roots.", name));
    for (const auto& [id, path] : envelope.artifacts)
        if (id.empty() || !approved(path)) diagnostics.push_back(Error("Runtime.Envelope.ArtifactPathEscaped",
            "Resolved artifact path is outside approved roots.", id));
    static const std::set<std::string> allowedEnvironment = {
        "DOTNET_ROOT", "SAGA_PLAY_SESSION_ID", "SAGA_RUNTIME_PROFILE"};
    for (const auto& [name, _] : envelope.environment)
        if (!allowedEnvironment.contains(name)) diagnostics.push_back(Error(
            "Runtime.Envelope.EnvironmentNotAllowed", "Environment entry is not allowlisted.", name));
    std::error_code error;
    const auto manifestBytes = ReadFile(envelope.canonicalManifestPath, error);
    if (error || Sha256Bytes(manifestBytes) != envelope.canonicalManifestHash)
        diagnostics.push_back(Error("Runtime.Envelope.ManifestHashMismatch",
            "Resolved canonical manifest bytes failed hash verification."));
    std::sort(diagnostics.begin(), diagnostics.end(), [](const auto& left, const auto& right)
    { return std::tie(left.code, left.subject) < std::tie(right.code, right.subject); });
    return diagnostics;
}

const RuntimeScriptBehavior* FindScriptBehavior(
    const std::vector<RuntimeScriptBehavior>& behaviors, std::string_view behaviorModuleId) noexcept
{
    for (const auto& behavior : behaviors)
        if (behavior.behaviorModuleId == behaviorModuleId) return &behavior;
    return nullptr;
}

} // namespace SagaRuntime::Play
