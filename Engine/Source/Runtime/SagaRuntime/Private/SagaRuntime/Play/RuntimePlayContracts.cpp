// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Core/Platform/ErrorText.h"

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
namespace
{
using Json = nlohmann::json;
RuntimeDiagnostic Error(std::string code, std::string message, std::string subject = {})
{ return {std::move(code), std::move(message), std::move(subject)}; }

std::string ReadFile(const std::filesystem::path& path, std::error_code& error)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) { error = std::make_error_code(std::errc::no_such_file_or_directory); return {}; }
    std::ostringstream bytes;
    bytes << input.rdbuf();
    if (!input.good() && !input.eof())
    { error = std::make_error_code(std::errc::io_error); return {}; }
    error.clear();
    return bytes.str();
}

std::string Canonical(const Json& value) { return value.dump(2) + "\n"; }

bool ExactFields(const Json& value, std::initializer_list<std::string_view> allowed)
{
    if (!value.is_object()) return false;
    const std::set<std::string_view> names(allowed);
    for (auto iterator = value.cbegin(); iterator != value.cend(); ++iterator)
        if (!names.contains(iterator.key())) return false;
    return true;
}

bool NonEmptyString(const Json& value, std::string_view name)
{
    const auto iterator = value.find(std::string(name));
    return iterator != value.end() && iterator->is_string() && !iterator->get_ref<const std::string&>().empty();
}

/// A string field holding one of `allowed`.
bool OneOfString(const Json& value, std::string_view name, std::initializer_list<std::string_view> allowed)
{
    if (!NonEmptyString(value, name)) return false;
    const auto& text = value.at(std::string(name)).get_ref<const std::string&>();
    return std::find(allowed.begin(), allowed.end(), text) != allowed.end();
}

/// The kinds of scene object (scene schema 3), as the packager writes them.
constexpr std::initializer_list<std::string_view> kRuntimeSceneKinds{
    "Group", "Part", "Sprite", "PhysicsBody", "Character", "PlayerStart",
    "TriggerZone", "Camera", "Light", "Tilemap"};

/// A number field, or `fallback` when it is missing or not a number.
double FiniteNumberOr(const Json& value, const char* name, double fallback)
{
    const auto iterator = value.find(name);
    return iterator != value.end() && iterator->is_number() ? iterator->get<double>() : fallback;
}

template <std::size_t N>
bool NumberArray(const Json& value, std::string_view name, std::array<double, N>& output)
{
    const auto iterator = value.find(std::string(name));
    if (iterator == value.end() || !iterator->is_array() || iterator->size() != N) return false;
    for (std::size_t index = 0; index < N; ++index)
    {
        if (!(*iterator)[index].is_number()) return false;
        output[index] = (*iterator)[index].get<double>();
        if (!std::isfinite(output[index])) return false;
    }
    return true;
}

std::optional<RuntimeFoldlight> ReadFoldlight(const Json& value, bool twoDimensional)
{
    if (!value.is_object() || value.size() != 2 || !value.contains("type") || value["type"] != "Foldlight")
        return std::nullopt;
    if (twoDimensional)
    {
        const double depth = FiniteNumberOr(value, "depth", std::numeric_limits<double>::quiet_NaN());
        if (!(std::abs(depth) <= std::numeric_limits<float>::max())) return std::nullopt;
        return RuntimeFoldlight{static_cast<float>(depth), false};
    }
    if (!value.contains("upright") || !value["upright"].is_boolean()) return std::nullopt;
    return RuntimeFoldlight{0.0f, value["upright"].get<bool>()};
}

/// A Joint2D component, or nothing when it breaks a rule. `self` is its
/// own object's id, which it may not join.
std::optional<RuntimeJoint2D> ReadJoint2D(const Json& component, const std::string& self)
{
    RuntimeJoint2D joint;
    if (!ExactFields(component, {"anchor", "axis", "breakForce", "collideConnected", "connectedAnchor",
                                 "connectedEntityId", "joint", "limit", "motor", "spring", "type"}) ||
        !OneOfString(component, "joint", {"Hinge", "Distance", "Slider", "Wheel", "Weld"}) ||
        !component.contains("connectedEntityId") || !component["connectedEntityId"].is_string() ||
        !NumberArray(component, "anchor", joint.anchor))
        return std::nullopt;
    joint.joint = component["joint"].get<std::string>();
    joint.connectedEntityId = component["connectedEntityId"].get<std::string>();
    if (joint.connectedEntityId == self) return std::nullopt;
    const bool distance = joint.joint == "Distance";
    const bool sliding = joint.joint == "Slider" || joint.joint == "Wheel";
    const auto far = [](const std::array<double, 2>& point)
    { return std::fabs(point[0]) > 10000.0 || std::fabs(point[1]) > 10000.0; };
    if (far(joint.anchor)) return std::nullopt;
    if (component.contains("connectedAnchor") &&
        (!distance || !NumberArray(component, "connectedAnchor", joint.connectedAnchor) || far(joint.connectedAnchor)))
        return std::nullopt;
    if (component.contains("axis") &&
        (!sliding || !NumberArray(component, "axis", joint.axis) || far(joint.axis) ||
         std::hypot(joint.axis[0], joint.axis[1]) < 1e-6))
        return std::nullopt;
    if (component.contains("collideConnected"))
    {
        if (!component["collideConnected"].is_boolean()) return std::nullopt;
        joint.collideConnected = component["collideConnected"].get<bool>();
    }
    std::array<double, 2> pair{};
    if (component.contains("limit"))
    {
        // A Hinge turns at most about 178 degrees each way.
        const double most = joint.joint == "Hinge" ? 3.1 : 10000.0;
        if (joint.joint == "Weld" || !NumberArray(component, "limit", pair) || pair[0] > pair[1] ||
            pair[0] < -most || pair[1] > most || (distance && pair[0] < 0.0))
            return std::nullopt;
        joint.limit = pair;
    }
    if (component.contains("motor"))
    {
        if (joint.joint == "Weld" || !NumberArray(component, "motor", pair) || std::fabs(pair[0]) > 1000.0 ||
            pair[1] < 0.0 || pair[1] > 1.0e7)
            return std::nullopt;
        joint.motor = pair;
    }
    if (component.contains("spring"))
    {
        if (!NumberArray(component, "spring", pair) || pair[0] < 0.0 || pair[0] > 60.0 || pair[1] < 0.0 ||
            pair[1] > 10.0)
            return std::nullopt;
        joint.spring = pair;
    }
    joint.breakForce = FiniteNumberOr(component, "breakForce", 0.0);
    if (component.contains("breakForce") &&
        (!component["breakForce"].is_number() || !(joint.breakForce >= 0.0) || joint.breakForce > 1.0e9))
        return std::nullopt;
    return joint;
}

bool Contained(const std::filesystem::path& root, const std::filesystem::path& path)
{
    std::error_code error;
    const auto canonicalRoot = std::filesystem::weakly_canonical(root, error);
    if (error) return false;
    const auto canonicalPath = std::filesystem::weakly_canonical(path, error);
    if (error) return false;
    const auto relative = canonicalPath.lexically_relative(canonicalRoot);
    return !relative.empty() && !relative.is_absolute() &&
        *relative.begin() != std::filesystem::path("..");
}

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

template <typename T>
ArtifactLoadResult<T> ArtifactFailure(std::string code, std::string message,
                                      const std::filesystem::path& path)
{
    ArtifactLoadResult<T> result;
    result.diagnostics.push_back(Error(std::move(code), std::move(message), path.generic_string()));
    return result;
}

bool ValidateWrapper(const Json& root, std::string_view type,
                     std::vector<RuntimeDiagnostic>& diagnostics)
{
    if (!ExactFields(root, {"artifactId", "artifactType", "contentHash", "cooker",
                            "dependencies", "payload", "provenance", "schemaVersion", "sourceHash"}) ||
        (root.value("schemaVersion", -1) != 1 &&
         root.value("schemaVersion", -1) != 2) ||
        root.value("artifactType", std::string{}) != type ||
        !NonEmptyString(root, "artifactId") || !root.contains("payload") || !root["payload"].is_object() ||
        !IsSha256(root.value("contentHash", std::string{})) ||
        !IsSha256(root.value("sourceHash", std::string{})))
    {
        diagnostics.push_back(Error("Runtime.Artifact.SchemaInvalid",
            "Runtime artifact wrapper schema, type, identity, or hash token is invalid.", std::string(type)));
        return false;
    }
    if (Sha256Bytes(Canonical(root["payload"])) != root["contentHash"].get<std::string>())
    {
        diagnostics.push_back(Error("Runtime.Artifact.ContentHashMismatch",
            "Runtime artifact payload does not match contentHash.", root["artifactId"].get<std::string>()));
        return false;
    }
    return true;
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

ArtifactLoadResult<RuntimeSceneArtifact> LoadRuntimeSceneArtifact(
    const std::filesystem::path& path, const ContentPack* pack)
{
    std::error_code error;
    const auto bytes = pack ? pack->Read(path, error) : ReadFile(path, error);
    if (error && pack) return ArtifactFailure<RuntimeSceneArtifact>(
        "Runtime.Content.ObjectInvalid", "Content.pak has a missing or damaged object.", path);
    if (error) return ArtifactFailure<RuntimeSceneArtifact>("Runtime.Scene.ReadFailed", SagaEngine::Core::ErrorText(error), path);
    Json root;
    try { root = Json::parse(bytes); }
    catch (const Json::exception& exception)
    { return ArtifactFailure<RuntimeSceneArtifact>("Runtime.Scene.JsonInvalid", exception.what(), path); }
    ArtifactLoadResult<RuntimeSceneArtifact> result;
    if (!ValidateWrapper(root, "runtime.scene", result.diagnostics)) return result;
    const auto& payload = root["payload"];
    const auto sceneSchema = payload.value("schemaVersion", 1);
    const bool payloadFieldsValid = sceneSchema == 1
        ? ExactFields(payload, {"entities", "sceneId"}) ||
          ExactFields(payload, {"entities", "sceneId", "schemaVersion"})
        : sceneSchema == 2
        ? ExactFields(payload, {"entities", "sceneId", "schemaVersion"})
        : sceneSchema == 3 &&
          ExactFields(payload, {"dimension", "entities", "sceneId", "schemaVersion"}) &&
          OneOfString(payload, "dimension", {"2D", "3D"});
    if (!payloadFieldsValid || !NonEmptyString(payload, "sceneId") ||
        !payload.contains("entities") || !payload["entities"].is_array())
    {
        result.diagnostics.push_back(Error("Runtime.Scene.PayloadInvalid",
            "Runtime scene payload requires only sceneId and entities."));
        return result;
    }
    RuntimeSceneArtifact scene;
    scene.schemaVersion = static_cast<std::uint32_t>(sceneSchema);
    scene.twoDimensional = sceneSchema == 3 && payload["dimension"] == "2D";
    scene.artifactId = root["artifactId"].get<std::string>();
    scene.contentHash = root["contentHash"].get<std::string>();
    scene.sourceHash = root["sourceHash"].get<std::string>();
    std::set<std::string> entityIds;
    std::set<std::string> attachmentIds;
    std::map<std::string, std::string> parents;
    for (const auto& source : payload["entities"])
    {
        const bool fields = sceneSchema >= 3
            ? ExactFields(source, {"components", "entityId", "kind", "name", "parentEntityId", "place"}) &&
              OneOfString(source, "kind", kRuntimeSceneKinds) &&
              OneOfString(source, "place", {"World", "ServerStorage", "PlayerTemplate"})
            : ExactFields(source, {"components", "entityId", "name", "parentEntityId"});
        if (!fields ||
            !NonEmptyString(source, "entityId") || !NonEmptyString(source, "name") ||
            !source.contains("components") || !source["components"].is_array())
        {
            result.diagnostics.push_back(Error("Runtime.Scene.EntityInvalid",
                "Runtime entity identity, name, kind, place, parent, or component array is invalid."));
            continue;
        }
        RuntimeSceneEntity entity;
        entity.entityId = source["entityId"].get<std::string>();
        entity.name = source["name"].get<std::string>();
        if (sceneSchema >= 3)
        {
            entity.kind = source["kind"].get<std::string>();
            const auto& place = source["place"].get_ref<const std::string&>();
            entity.place = place == "ServerStorage" ? RuntimeScenePlace::ServerStorage
                : place == "PlayerTemplate" ? RuntimeScenePlace::PlayerTemplate
                : RuntimeScenePlace::World;
        }
        if (!entityIds.insert(entity.entityId).second)
            result.diagnostics.push_back(Error("Runtime.Scene.EntityDuplicate",
                "Runtime scene entity ids must be unique.", entity.entityId));
        if (!source["parentEntityId"].is_null())
        {
            if (!source["parentEntityId"].is_string() || source["parentEntityId"].get_ref<const std::string&>().empty())
                result.diagnostics.push_back(Error("Runtime.Scene.ParentInvalid",
                    "Runtime parent identity must be null or a non-empty string.", entity.entityId));
            else
            {
                entity.parentEntityId = source["parentEntityId"].get<std::string>();
                parents[entity.entityId] = *entity.parentEntityId;
            }
        }
        std::set<std::string> componentTypes;
        for (const auto& component : source["components"])
        {
            if (!NonEmptyString(component, "type"))
            { result.diagnostics.push_back(Error("Runtime.Scene.ComponentInvalid", "Component type is required.", entity.entityId)); continue; }
            const auto type = component["type"].get<std::string>();
            const bool repeatable = type == "ScriptActionBinding" ||
                type == "ScriptEventBinding" || type == "BehaviorAttachment" || type == "Joint2D";
            if (!repeatable && !componentTypes.insert(type).second)
            { result.diagnostics.push_back(Error("Runtime.Scene.ComponentDuplicate", "Singular component type is duplicated.", entity.entityId + "#" + type)); continue; }
            if (type == "Transform")
            {
                if (!ExactFields(component, {"position", "rotation", "scale", "type"}) ||
                    !NumberArray(component, "position", entity.transform.position) ||
                    !NumberArray(component, "rotation", entity.transform.rotation) ||
                    !NumberArray(component, "scale", entity.transform.scale))
                    result.diagnostics.push_back(Error("Runtime.Scene.TransformInvalid", "Transform vectors are malformed or non-finite.", entity.entityId));
            }
            else if (type == "MeshRenderer")
            {
                if (!ExactFields(component, {"materialAssetId", "materialHash", "meshAssetId", "meshHash", "type"}) ||
                    !NonEmptyString(component, "meshAssetId") || !NonEmptyString(component, "materialAssetId") ||
                    !IsSha256(component.value("meshHash", std::string{})) ||
                    !IsSha256(component.value("materialHash", std::string{})))
                    result.diagnostics.push_back(Error("Runtime.Scene.MeshRendererInvalid", "MeshRenderer identities and hashes are invalid.", entity.entityId));
                else entity.meshRenderer = RuntimeMeshRenderer{
                    {component["meshAssetId"].get<std::string>(), component["meshHash"].get<std::string>()},
                    {component["materialAssetId"].get<std::string>(), component["materialHash"].get<std::string>()}};
            }
            else if (type == "Sprite" && sceneSchema >= 2)
            {
                RuntimeSprite sprite;
                const auto layer = FiniteNumberOr(component, "layer", -1.0);
                const auto order = FiniteNumberOr(component, "order", std::numeric_limits<double>::quiet_NaN());
                if (!ExactFields(component, {"color", "flipX", "flipY", "layer", "order", "sortByY", "type"}) ||
                    (component.contains("sortByY") && !component["sortByY"].is_boolean()) ||
                    !NumberArray(component, "color", sprite.color) ||
                    std::any_of(sprite.color.begin(), sprite.color.end(),
                        [](const double value) { return value < 0.0; }) ||
                    !component.contains("flipX") || !component["flipX"].is_boolean() ||
                    !component.contains("flipY") || !component["flipY"].is_boolean() ||
                    !(layer >= 0.0 && layer <= 2.0) || std::floor(layer) != layer ||
                    !std::isfinite(order) || std::floor(order) != order || std::fabs(order) > 1.0e6)
                    result.diagnostics.push_back(Error("Runtime.Scene.SpriteInvalid",
                        "Sprite needs color[4], flipX, flipY, a layer from 0 to 2 and a whole order.",
                        entity.entityId));
                else
                {
                    sprite.flipX = component["flipX"].get<bool>();
                    sprite.flipY = component["flipY"].get<bool>();
                    sprite.layer = static_cast<std::int32_t>(layer);
                    sprite.order = static_cast<std::int32_t>(order);
                    sprite.sortByY = component.value("sortByY", false);
                    entity.sprite = sprite;
                }
            }
            else if (type == "SpriteAnimation" && sceneSchema >= 2)
            {
                RuntimeSpriteAnimation animation;
                const auto view = !component.contains("view") ? std::string{"Side"}
                    : component["view"].is_string() ? component["view"].get<std::string>() : std::string{};
                bool valid = ExactFields(component, {"clips", "faceMovement", "followMotion", "playing", "type", "view"}) &&
                    (view == "Side" || view == "TopDown") &&
                    component.contains("clips") && component["clips"].is_array() &&
                    !component["clips"].empty() && component["clips"].size() <= 64 &&
                    NonEmptyString(component, "playing") &&
                    component.contains("followMotion") && component["followMotion"].is_boolean() &&
                    component.contains("faceMovement") && component["faceMovement"].is_boolean();
                std::set<std::string> names;
                for (const auto& clip : valid ? component["clips"] : Json::array())
                {
                    RuntimeSpriteClip parsed;
                    const auto fps = FiniteNumberOr(clip, "framesPerSecond", -1.0);
                    if (!ExactFields(clip, {"events", "frames", "framesPerSecond", "loop", "name"}) || !NonEmptyString(clip, "name") ||
                        !(fps > 0.0 && fps <= 120.0) || !clip.contains("loop") || !clip["loop"].is_boolean() ||
                        !clip.contains("frames") || !clip["frames"].is_array() || clip["frames"].empty() ||
                        clip["frames"].size() > 256)
                    { valid = false; break; }
                    parsed.name = clip["name"].get<std::string>();
                    parsed.framesPerSecond = fps;
                    parsed.loop = clip["loop"].get<bool>();
                    for (const auto& frame : clip["frames"])
                    {
                        if (!ExactFields(frame, {"materialAssetId", "materialHash", "meshAssetId", "meshHash"}) ||
                            !NonEmptyString(frame, "meshAssetId") || !NonEmptyString(frame, "materialAssetId") ||
                            !IsSha256(frame.value("meshHash", std::string{})) ||
                            !IsSha256(frame.value("materialHash", std::string{})))
                        { valid = false; break; }
                        parsed.frames.push_back(RuntimeMeshRenderer{
                            {frame["meshAssetId"].get<std::string>(), frame["meshHash"].get<std::string>()},
                            {frame["materialAssetId"].get<std::string>(), frame["materialHash"].get<std::string>()}});
                    }
                    if (valid && clip.contains("events"))
                    {
                        const auto& events = clip["events"];
                        valid = events.is_array() && events.size() <= 16;
                        for (const auto& event : valid ? events : Json::array())
                        {
                            const auto at = FiniteNumberOr(event, "frame", -1.0);
                            if (!ExactFields(event, {"frame", "name"}) || !NonEmptyString(event, "name") ||
                                !(at >= 1.0 && at <= static_cast<double>(parsed.frames.size())) ||
                                std::floor(at) != at)
                            { valid = false; break; }
                            parsed.events.push_back({static_cast<std::size_t>(at), event["name"].get<std::string>()});
                        }
                    }
                    if (!valid || !names.insert(parsed.name).second) { valid = false; break; }
                    animation.clips.push_back(std::move(parsed));
                }
                if (valid)
                {
                    animation.playing = component["playing"].get<std::string>();
                    animation.followMotion = component["followMotion"].get<bool>();
                    animation.faceMovement = component["faceMovement"].get<bool>();
                    animation.topDown = view == "TopDown";
                    valid = names.contains(animation.playing);
                }
                if (!valid)
                    result.diagnostics.push_back(Error("Runtime.Scene.SpriteAnimationInvalid",
                        "SpriteAnimation needs named clips of 1 to 256 frames at 0 to 120 frames a second, at most 16 events on their frames each, plays one of them and is seen from the Side or TopDown.",
                        entity.entityId));
                else entity.spriteAnimation = std::move(animation);
            }
            else if (type == "Camera2D" && sceneSchema >= 2)
            {
                RuntimeCamera2D camera;
                const auto smoothing = FiniteNumberOr(component, "smoothing", -1.0);
                const auto pixels = FiniteNumberOr(component, "pixelsPerUnit", -1.0);
                bool valid = ExactFields(component, {"bounds", "deadZone", "followEntityId", "offset",
                                                     "pixelsPerUnit", "smoothing", "type"}) &&
                    component.contains("followEntityId") && component["followEntityId"].is_string() &&
                    smoothing >= 0.0 && smoothing <= 10.0 && pixels >= 0.0 && pixels <= 10000.0 &&
                    NumberArray(component, "offset", camera.offset) &&
                    NumberArray(component, "deadZone", camera.deadZone) &&
                    camera.deadZone[0] >= 0.0 && camera.deadZone[1] >= 0.0;
                if (valid && component.contains("bounds"))
                {
                    const auto& bounds = component["bounds"];
                    valid = ExactFields(bounds, {"max", "min"}) && NumberArray(bounds, "min", camera.boundsMin) &&
                        NumberArray(bounds, "max", camera.boundsMax) &&
                        camera.boundsMin[0] < camera.boundsMax[0] && camera.boundsMin[1] < camera.boundsMax[1];
                    camera.bounded = valid;
                }
                if (!valid)
                    result.diagnostics.push_back(Error("Runtime.Scene.Camera2DInvalid",
                        "Camera2D needs who it follows, smoothing from 0 to 10, offset[2], a dead zone of at least 0, "
                        "pixels per meter of at least 0 and, when bounded, min below max.", entity.entityId));
                else
                {
                    camera.followEntityId = component["followEntityId"].get<std::string>();
                    camera.smoothing = smoothing;
                    camera.pixelsPerUnit = pixels;
                    entity.camera2D = std::move(camera);
                }
            }
            else if (type == "Foldlight" && sceneSchema >= 3)
            {
                entity.foldlight = ReadFoldlight(component, scene.twoDimensional);
                if (!entity.foldlight)
                    result.diagnostics.push_back(Error("Runtime.Scene.FoldlightInvalid",
                        "Foldlight requires finite depth in 2D or a boolean upright in 3D.", entity.entityId));
            }
            else if (type == "Parallax" && sceneSchema >= 2)
            {
                std::array<double, 2> factor{1.0, 1.0};
                if (!ExactFields(component, {"factor", "type"}) || !NumberArray(component, "factor", factor) ||
                    factor[0] < 0.0 || factor[0] > 2.0 || factor[1] < 0.0 || factor[1] > 2.0)
                    result.diagnostics.push_back(Error("Runtime.Scene.ParallaxInvalid",
                        "Parallax needs factor[2], each from 0 to 2.", entity.entityId));
                else entity.parallax = factor;
            }
            else if (type == "SceneFade" && sceneSchema >= 2)
            {
                RuntimeSceneFade fade;
                fade.fadeOut = FiniteNumberOr(component, "fadeOut", -1.0);
                fade.fadeIn = FiniteNumberOr(component, "fadeIn", -1.0);
                if (!ExactFields(component, {"color", "fadeIn", "fadeOut", "type"}) ||
                    fade.fadeOut < 0.0 || fade.fadeOut > 5.0 || fade.fadeIn < 0.0 || fade.fadeIn > 5.0 ||
                    !NumberArray(component, "color", fade.color) ||
                    std::any_of(fade.color.begin(), fade.color.end(),
                        [](const double value) { return value < 0.0 || value > 1.0; }))
                    result.diagnostics.push_back(Error("Runtime.Scene.SceneFadeInvalid",
                        "SceneFade needs fadeOut and fadeIn from 0 to 5 seconds and color[3], each from 0 to 1.",
                        entity.entityId));
                else entity.sceneFade = fade;
            }
            else if (type == "Gravity2D" && sceneSchema >= 2)
            {
                std::array<double, 2> gravity{};
                if (!ExactFields(component, {"gravity", "type"}) || !NumberArray(component, "gravity", gravity) ||
                    std::any_of(gravity.begin(), gravity.end(),
                        [](const double value) { return std::fabs(value) > 1000.0; }))
                    result.diagnostics.push_back(Error("Runtime.Scene.Gravity2DInvalid",
                        "Gravity2D needs gravity[2], across and up, each from -1000 to 1000.", entity.entityId));
                else entity.gravity2D = gravity;
            }
            else if (type == "Joint2D" && sceneSchema >= 2)
            {
                auto joint = ReadJoint2D(component, entity.entityId);
                if (!scene.twoDimensional || !joint || entity.joints2D.size() >= kMaxJoints2DPerEntity)
                    result.diagnostics.push_back(Error("Runtime.Scene.Joint2DInvalid",
                        "Joint2D works in a 2D scene, at most 8 to an object: a Hinge, Distance, Slider, Wheel or "
                        "Weld to another object or to the world, with an anchor, and a limit, motor, spring and "
                        "break force each in range.", entity.entityId));
                else entity.joints2D.push_back(std::move(*joint));
            }
            else if (type == "BehaviorAttachment")
            {
                if (!ExactFields(component, {"attachmentId", "behaviorModuleId", "enabled",
                                              "instanceConfiguration", "requiredCapabilities",
                                              "scriptArtifactLogicalId", "type"}) ||
                    !NonEmptyString(component, "attachmentId") ||
                    !NonEmptyString(component, "behaviorModuleId") ||
                    !NonEmptyString(component, "scriptArtifactLogicalId") ||
                    !component.contains("enabled") || !component["enabled"].is_boolean() ||
                    !component.contains("instanceConfiguration") || !component["instanceConfiguration"].is_object() ||
                    !component.contains("requiredCapabilities") || !component["requiredCapabilities"].is_array())
                    result.diagnostics.push_back(Error("Runtime.Scene.BehaviorAttachmentInvalid", "BehaviorAttachment logical runtime contract is invalid.", entity.entityId));
                else
                {
                    RuntimeScriptBehavior behavior;
                    behavior.attachmentId = component["attachmentId"].get<std::string>();
                    behavior.behaviorModuleId = component["behaviorModuleId"].get<std::string>();
                    if (!attachmentIds.insert(behavior.attachmentId).second ||
                        !behavior.behaviorModuleId.starts_with("behavior://"))
                        result.diagnostics.push_back(Error(
                            "Runtime.Scene.BehaviorAttachmentIdentityInvalid",
                            "Attachment ids must be unique and module ids must use behavior://.",
                            entity.entityId));
                    behavior.scriptArtifactLogicalId = component["scriptArtifactLogicalId"].get<std::string>();
                    behavior.enabled = component["enabled"].get<bool>();
                    behavior.instanceConfigurationCanonicalJson = Canonical(component["instanceConfiguration"]);
                    for (const auto& capability : component["requiredCapabilities"])
                        if (capability.is_string() && !capability.get_ref<const std::string&>().empty())
                            behavior.requiredCapabilities.push_back(capability.get<std::string>());
                        else result.diagnostics.push_back(Error("Runtime.Scene.CapabilityInvalid", "Script capability is invalid.", entity.entityId));
                    // Instances are keyed by entity and module: one of each per entity.
                    if (FindScriptBehavior(entity.scriptBehaviors, behavior.behaviorModuleId))
                        result.diagnostics.push_back(Error("Runtime.Scene.BehaviorAttachmentModuleDuplicate",
                            "An entity holds each behavior module at most once.", entity.entityId));
                    entity.scriptBehaviors.push_back(std::move(behavior));
                }
            }
            else if (type == "ScriptBehavior")
            {
                if (!ExactFields(component, {"behaviorTypeId", "instanceConfiguration",
                                              "requiredCapabilities", "scriptArtifactLogicalId",
                                              "type"}) ||
                    !NonEmptyString(component, "behaviorTypeId") ||
                    !NonEmptyString(component, "scriptArtifactLogicalId") ||
                    !component.contains("instanceConfiguration") ||
                    !component["instanceConfiguration"].is_object() ||
                    !component.contains("requiredCapabilities") ||
                    !component["requiredCapabilities"].is_array())
                    result.diagnostics.push_back(Error("Runtime.Scene.ScriptBehaviorInvalid",
                        "Legacy ScriptBehavior runtime contract is invalid.", entity.entityId));
                else
                {
                    RuntimeScriptBehavior behavior;
                    behavior.behaviorModuleId = component["behaviorTypeId"].get<std::string>();
                    behavior.attachmentId = "legacy-attachment://" + entity.entityId + "/" +
                        behavior.behaviorModuleId;
                    behavior.scriptArtifactLogicalId =
                        component["scriptArtifactLogicalId"].get<std::string>();
                    behavior.instanceConfigurationCanonicalJson =
                        Canonical(component["instanceConfiguration"]);
                    behavior.legacyCSharpTypeIdentity = true;
                    for (const auto& capability : component["requiredCapabilities"])
                        if (capability.is_string() &&
                            !capability.get_ref<const std::string&>().empty())
                            behavior.requiredCapabilities.push_back(capability.get<std::string>());
                        else result.diagnostics.push_back(Error("Runtime.Scene.CapabilityInvalid",
                            "Script capability is invalid.", entity.entityId));
                    if (FindScriptBehavior(entity.scriptBehaviors, behavior.behaviorModuleId))
                        result.diagnostics.push_back(Error("Runtime.Scene.BehaviorAttachmentModuleDuplicate",
                            "An entity holds each behavior module at most once.", entity.entityId));
                    entity.scriptBehaviors.push_back(std::move(behavior));
                }
            }
            else if (type == "ScriptActionBinding")
            {
                const bool legacy = component.contains("behaviorTypeId");
                const bool shape = legacy
                    ? ExactFields(component, {"behaviorTypeId", "inputActionId",
                                               "namedActionId", "type"})
                    : ExactFields(component, {"behaviorModuleId", "inputActionId",
                                               "namedActionId", "targetAttachmentId", "type"});
                if (!shape ||
                    !(legacy ? NonEmptyString(component, "behaviorTypeId") :
                        NonEmptyString(component, "behaviorModuleId") &&
                        NonEmptyString(component, "targetAttachmentId")) ||
                    !NonEmptyString(component, "inputActionId") ||
                    !NonEmptyString(component, "namedActionId"))
                    result.diagnostics.push_back(Error("Runtime.Scene.ActionBindingInvalid", "Script action binding identities are required.", entity.entityId));
                else entity.actionBindings.push_back({component["inputActionId"].get<std::string>(),
                    component[legacy ? "behaviorTypeId" : "behaviorModuleId"].get<std::string>(),
                    legacy ? std::string{} : component["targetAttachmentId"].get<std::string>(),
                    component["namedActionId"].get<std::string>()});
            }
            else if (type == "TriggerParticipant" && sceneSchema >= 2)
            {
                RuntimeTriggerParticipant participant;
                if (!ExactFields(component, {"bounds", "category", "type"}) ||
                    !NumberArray(component, "bounds", participant.bounds) ||
                    std::any_of(participant.bounds.begin(), participant.bounds.end(),
                        [](const double value) { return value <= 0.0; }) ||
                    !NonEmptyString(component, "category"))
                    result.diagnostics.push_back(Error("Runtime.Scene.TriggerParticipantInvalid",
                        "TriggerParticipant requires positive bounds and category.", entity.entityId));
                else
                {
                    participant.category = component["category"].get<std::string>();
                    entity.triggerParticipant = std::move(participant);
                }
            }
            else if (type == "TriggerVolume" && sceneSchema >= 2)
            {
                RuntimeTriggerVolume volume;
                if (!ExactFields(component, {"acceptedCategory", "bounds", "enabled", "type"}) ||
                    !NumberArray(component, "bounds", volume.bounds) ||
                    std::any_of(volume.bounds.begin(), volume.bounds.end(),
                        [](const double value) { return value <= 0.0; }) ||
                    !component.contains("enabled") || !component["enabled"].is_boolean() ||
                    !NonEmptyString(component, "acceptedCategory"))
                    result.diagnostics.push_back(Error("Runtime.Scene.TriggerVolumeInvalid",
                        "TriggerVolume requires positive bounds, enabled, and acceptedCategory.",
                        entity.entityId));
                else
                {
                    volume.enabled = component["enabled"].get<bool>();
                    volume.acceptedCategory =
                        component["acceptedCategory"].get<std::string>();
                    entity.triggerVolume = std::move(volume);
                }
            }
            else if (type == "ScriptEventBinding" && sceneSchema >= 2)
            {
                const bool legacy = component.contains("behaviorTypeId");
                const bool shape = legacy
                    ? ExactFields(component, {"behaviorTypeId", "eventType", "namedActionId",
                                               "sourceEntityId", "targetEntityId", "type"})
                    : ExactFields(component, {"behaviorModuleId", "eventType", "namedActionId",
                                               "sourceEntityId", "targetAttachmentId",
                                               "targetEntityId", "type"});
                if (!shape ||
                    !(legacy ? NonEmptyString(component, "behaviorTypeId") :
                        NonEmptyString(component, "behaviorModuleId") &&
                        NonEmptyString(component, "targetAttachmentId")) ||
                    !NonEmptyString(component, "namedActionId") ||
                    !NonEmptyString(component, "sourceEntityId") ||
                    !NonEmptyString(component, "targetEntityId") ||
                    (component.value("eventType", std::string{}) != "TriggerEnter" &&
                     component.value("eventType", std::string{}) != "TriggerExit" &&
                     component.value("eventType", std::string{}) != "FocusLost"))
                    result.diagnostics.push_back(Error("Runtime.Scene.EventBindingInvalid",
                        "ScriptEventBinding identities and event type are invalid.",
                        entity.entityId));
                else entity.eventBindings.push_back({
                    component["eventType"].get<std::string>(),
                    component["sourceEntityId"].get<std::string>(),
                    component["targetEntityId"].get<std::string>(),
                    component[legacy ? "behaviorTypeId" : "behaviorModuleId"].get<std::string>(),
                    legacy ? std::string{} : component["targetAttachmentId"].get<std::string>(),
                    component["namedActionId"].get<std::string>()});
            }
            else if (type == "RigidBody" && sceneSchema >= 2)
            {
                RuntimeRigidBody body;
                const auto finite = [&](const char* name, double& out)
                {
                    out = FiniteNumberOr(component, name, std::numeric_limits<double>::quiet_NaN());
                    return std::isfinite(out);
                };
                if (!ExactFields(component, {"angularDamping", "bodyType", "fixedRotation",
                                              "gravityScale", "linearDamping", "mass", "type"}) ||
                    !NonEmptyString(component, "bodyType") ||
                    !finite("mass", body.mass) || !finite("linearDamping", body.linearDamping) ||
                    !finite("angularDamping", body.angularDamping) ||
                    !finite("gravityScale", body.gravityScale) ||
                    !component["fixedRotation"].is_boolean() ||
                    body.mass <= 0.0 || body.linearDamping < 0.0 || body.angularDamping < 0.0)
                    result.diagnostics.push_back(Error("Runtime.Scene.RigidBodyInvalid",
                        "RigidBody values are malformed or out of range.", entity.entityId));
                else
                {
                    body.bodyType = component["bodyType"].get<std::string>();
                    body.fixedRotation = component["fixedRotation"].get<bool>();
                    if (body.bodyType != "Dynamic" && body.bodyType != "Kinematic" &&
                        body.bodyType != "Static")
                        result.diagnostics.push_back(Error("Runtime.Scene.RigidBodyInvalid",
                            "RigidBody bodyType must be Dynamic, Kinematic, or Static.", entity.entityId));
                    else entity.rigidBody = std::move(body);
                }
            }
            else if (type == "Collider" && sceneSchema >= 2)
            {
                RuntimeCollider collider;
                const auto friction = FiniteNumberOr(component, "friction", -1.0);
                const auto restitution = FiniteNumberOr(component, "restitution", -1.0);
                const auto layer = FiniteNumberOr(component, "layer", -1.0);
                if (!ExactFields(component, {"center", "friction", "isTrigger", "layer", "oneWay",
                                              "points", "restitution", "shape", "size", "type"}) ||
                    !NonEmptyString(component, "shape") ||
                    !NumberArray(component, "size", collider.size) ||
                    !NumberArray(component, "center", collider.center) ||
                    std::any_of(collider.size.begin(), collider.size.end(),
                        [](const double value) { return !(value > 0.0); }) ||
                    !std::isfinite(friction) || friction < 0.0 ||
                    !std::isfinite(restitution) || restitution < 0.0 || restitution > 1.0 ||
                    !std::isfinite(layer) || layer < 0.0 || layer > 31.0 || std::floor(layer) != layer ||
                    !component["isTrigger"].is_boolean())
                    result.diagnostics.push_back(Error("Runtime.Scene.ColliderInvalid",
                        "Collider values are malformed or out of range.", entity.entityId));
                else
                {
                    collider.shape = component["shape"].get<std::string>();
                    collider.friction = friction;
                    collider.restitution = restitution;
                    collider.layer = static_cast<std::uint32_t>(layer);
                    collider.isTrigger = component["isTrigger"].get<bool>();
                    // A polygon's corners or an edge's line, on the X/Y plane.
                    bool pointsValid = true;
                    if (const auto points = component.find("points"); points != component.end())
                    {
                        pointsValid = points->is_array();
                        for (const auto& point : pointsValid ? *points : Json::array())
                        {
                            if (!point.is_array() || point.size() != 2 || !point[0].is_number() ||
                                !point[1].is_number() || !std::isfinite(point[0].get<double>()) ||
                                !std::isfinite(point[1].get<double>()))
                            {
                                pointsValid = false;
                                break;
                            }
                            collider.points.push_back({point[0].get<double>(), point[1].get<double>()});
                        }
                    }
                    if (const auto oneWay = component.find("oneWay"); oneWay != component.end())
                    {
                        pointsValid = pointsValid && oneWay->is_boolean();
                        collider.oneWay = oneWay->is_boolean() && oneWay->get<bool>();
                    }
                    const auto pointCount = collider.points.size();
                    const bool planar = collider.shape == "Polygon" || collider.shape == "Edge";
                    if (collider.shape != "Box" && collider.shape != "Sphere" &&
                        collider.shape != "Capsule" && !planar)
                        result.diagnostics.push_back(Error("Runtime.Scene.ColliderInvalid",
                            "Collider shape must be Box, Sphere, Capsule, Polygon or Edge.", entity.entityId));
                    else if (!pointsValid ||
                             (collider.shape == "Polygon" && (pointCount < 3 || pointCount > 8)) ||
                             (collider.shape == "Edge" && (pointCount < 2 || pointCount > 256)) ||
                             (!planar && pointCount != 0))
                        result.diagnostics.push_back(Error("Runtime.Scene.ColliderInvalid",
                            "A Polygon collider needs 3 to 8 points and an Edge 2 to 256, each [x, y]; "
                            "other shapes have none.", entity.entityId));
                    else entity.collider = std::move(collider);
                }
            }
            else if ((type == "PointLight" || type == "SpotLight") && sceneSchema >= 2)
            {
                RuntimeLocalLight light;
                light.spot = type == "SpotLight";
                light.intensity = FiniteNumberOr(component, "intensity", -1.0);
                light.range = FiniteNumberOr(component, "range", -1.0);
                light.innerConeDegrees = light.spot ? FiniteNumberOr(component, "innerConeDegrees", -1.0) : 0.0;
                light.outerConeDegrees = light.spot ? FiniteNumberOr(component, "outerConeDegrees", -1.0) : 1.0;
                const bool shape = light.spot
                    ? ExactFields(component, {"color", "innerConeDegrees", "intensity",
                                               "outerConeDegrees", "range", "type"})
                    : ExactFields(component, {"color", "intensity", "range", "type"});
                if (!shape || !NumberArray(component, "color", light.color) ||
                    std::any_of(light.color.begin(), light.color.end(), [](double value) { return value < 0.0; }) ||
                    !std::isfinite(light.intensity) || light.intensity < 0.0 ||
                    !std::isfinite(light.range) || light.range <= 0.0 ||
                    !std::isfinite(light.innerConeDegrees) || !std::isfinite(light.outerConeDegrees) ||
                    light.innerConeDegrees < 0.0 || light.outerConeDegrees <= light.innerConeDegrees ||
                    light.outerConeDegrees >= 180.0)
                    result.diagnostics.push_back(Error("Runtime.Scene.LocalLightInvalid",
                        "Point or spot light values are malformed or out of range.", entity.entityId));
                else if (entity.localLight)
                    result.diagnostics.push_back(Error("Runtime.Scene.ComponentDuplicate",
                        "An entity holds one point or spot light.", entity.entityId + "#" + type));
                else entity.localLight = std::move(light);
            }
            else if (type == "Camera")
            {
                // Perspective cameras have a field of view; orthographic
                // ones (2D games) a size, half the height they show.
                const bool orthographic = component.value("projection", std::string{}) == "Orthographic";
                const auto spread = component.value(
                    orthographic ? "orthographicSize" : "verticalFovDegrees", -1.0);
                const auto nearClip = component.value("nearClip", -1.0);
                const auto farClip = component.value("farClip", -1.0);
                const bool spreadValid = std::isfinite(spread) && (orthographic ? spread > 0.0 :
                    component.value("projection", std::string{}) == "Perspective" &&
                    spread > 0.0 && spread < 180.0);
                if (!ExactFields(component, {"farClip", "nearClip", "primary", "projection", "type",
                                              orthographic ? "orthographicSize" : "verticalFovDegrees"}) ||
                    !spreadValid ||
                    !component.contains("primary") || !component["primary"].is_boolean() ||
                    !std::isfinite(nearClip) || !std::isfinite(farClip) ||
                    nearClip <= 0.0 || farClip <= nearClip)
                    result.diagnostics.push_back(Error("Runtime.Scene.CameraInvalid",
                        "Runtime camera values are malformed or non-finite.", entity.entityId));
                else
                {
                    entity.primaryCamera = component["primary"].get<bool>();
                    if (orthographic) entity.orthographicSize = spread;
                    else entity.verticalFovDegrees = spread;
                    entity.nearClip = nearClip;
                    entity.farClip = farClip;
                }
            }
            else if (type == "DirectionalLight")
            {
                std::array<double, 3> color{};
                const auto intensity = component.value("intensity", -1.0);
                if (!ExactFields(component, {"castsShadows", "color", "intensity", "type"}) ||
                    !NumberArray(component, "color", color) ||
                    std::any_of(color.begin(), color.end(), [](double value) { return value < 0.0; }) ||
                    !std::isfinite(intensity) || intensity < 0.0 ||
                    !component.contains("castsShadows") || !component["castsShadows"].is_boolean())
                    result.diagnostics.push_back(Error("Runtime.Scene.DirectionalLightInvalid",
                        "Runtime directional-light values are malformed or non-finite.", entity.entityId));
                else
                {
                    entity.directionalLight = true;
                    entity.lightColor = color;
                    entity.lightIntensity = intensity;
                    entity.castsShadows = component["castsShadows"].get<bool>();
                }
            }
            else result.diagnostics.push_back(Error("Runtime.Scene.ComponentUnknown", "Unsupported runtime scene component.", type));
        }
        // Sprites cook to both a Sprite and its MeshRenderer, regardless of component order.
        if (entity.foldlight && (!entity.meshRenderer || scene.twoDimensional == entity.sprite.has_value()))
            result.diagnostics.push_back(Error("Runtime.Scene.FoldlightTarget",
                "Foldlight needs a model in 2D or a sprite in 3D.", entity.entityId));
        if (!componentTypes.contains("Transform")) result.diagnostics.push_back(Error(
            "Runtime.Scene.TransformMissing", "Every runtime entity requires Transform.", entity.entityId));
        scene.entities.push_back(std::move(entity));
    }
    for (const auto& [child, parent] : parents)
        if (!entityIds.contains(parent)) result.diagnostics.push_back(Error(
            "Runtime.Scene.ParentMissing", "Runtime parent entity does not exist.", child));
    for (const auto& entity : scene.entities)
        for (const auto& binding : entity.eventBindings)
        {
            if (!entityIds.contains(binding.sourceEntityId))
                result.diagnostics.push_back(Error("Runtime.Scene.EventSourceMissing",
                    "Script event source entity does not exist.", binding.sourceEntityId));
            if (!entityIds.contains(binding.targetEntityId))
                result.diagnostics.push_back(Error("Runtime.Scene.EventTargetMissing",
                    "Script event target entity does not exist.", binding.targetEntityId));
        }
    for (const auto& entity : scene.entities)
        for (const auto& joint : entity.joints2D)
            if (!joint.connectedEntityId.empty() && !entityIds.contains(joint.connectedEntityId))
                result.diagnostics.push_back(Error("Runtime.Scene.Joint2DTargetMissing",
                    "A Joint2D's connected object does not exist.", entity.entityId));
    for (const auto& id : entityIds)
    {
        std::set<std::string> visited;
        auto cursor = id;
        while (parents.contains(cursor))
        {
            cursor = parents.at(cursor);
            if (!visited.insert(cursor).second)
            { result.diagnostics.push_back(Error("Runtime.Scene.ParentCycle", "Runtime entity hierarchy contains a cycle.", id)); break; }
        }
    }
    if (result.diagnostics.empty()) result.value = std::move(scene);
    return result;
}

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
