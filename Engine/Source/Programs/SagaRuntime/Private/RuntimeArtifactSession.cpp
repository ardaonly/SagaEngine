// SPDX-License-Identifier: MPL-2.0

#include "RuntimeArtifactSession.h"

#include "RuntimeGameplayResultWriter.h"
#include "RuntimeLaunchSession.h"

#include <stdexcept>

namespace SagaRuntimeApp
{

bool RuntimeArtifactSession::VerifyFiles(
    const std::map<std::string, std::filesystem::path>& paths,
    const std::vector<SagaRuntime::Play::ArtifactIdentity>& identities,
    std::vector<SagaRuntime::Play::RuntimeDiagnostic>& diagnostics)
{
    bool valid = true;
    for (const auto& identity : identities)
        valid = RuntimeLaunchSession::VerifyFile(paths, identity, diagnostics) && valid;
    return valid;
}

namespace
{
using Json = nlohmann::json;
namespace Play = SagaRuntime::Play;

void VerifyDependencies(const Play::ResolvedLocalLaunchEnvelope& envelope,
    const Play::CanonicalRuntimeLaunchManifest& launch,
    std::vector<Play::RuntimeDiagnostic>& diagnostics,
    std::filesystem::path& nativeScriptLibrary)
{
    if (launch.runtimeBridge.abi != "NativeCallbackTable.v20+NamedAction.v1" ||
        launch.runtimeBridge.targetFramework != "net10.0")
    {
        diagnostics.push_back({"Runtime.Bridge.AbiMismatch",
            "RuntimeBridge ABI or target framework is incompatible with this SagaRuntime.",
            launch.runtimeBridge.logicalReferenceId});
    }
    // Input and UI are optional: a project may have no input maps or UI documents.
    const bool hasInput = !launch.input.logicalId.empty();
    const bool hasUi = launch.schemaVersion >= 2 && !launch.uiSet.logicalId.empty();
    // A published game ships its scripts and the bridge compiled ahead of
    // time into one native library. Its manifest names the verified files it
    // was built from, which then no longer need to be present.
    if (const auto native = envelope.artifacts.find("scripts.native-library");
        native != envelope.artifacts.end())
    {
        const auto manifestPath = envelope.artifacts.find("scripts.native-manifest");
        Json nativeManifest;
        try
        {
            if (manifestPath != envelope.artifacts.end())
                nativeManifest = Json::parse(RuntimeLaunchSession::ReadFile(manifestPath->second));
        }
        catch (const Json::exception&) {}
        const auto compiledFrom = nativeManifest.is_object()
            ? nativeManifest.value("compiledFrom", Json::object()) : Json::object();
        if (!nativeManifest.is_object() || nativeManifest.value("schemaVersion", -1) != 1 ||
            nativeManifest.value("libraryHash", std::string{}) !=
                Play::Sha256Bytes(RuntimeLaunchSession::ReadFile(native->second)) ||
            compiledFrom.value("scriptAssembly", std::string{}) != launch.scriptAssembly.hash ||
            compiledFrom.value("scriptRuntimeConfig", std::string{}) !=
                launch.scriptRuntimeConfig.hash ||
            compiledFrom.value("runtimeBridge", std::string{}) != launch.runtimeBridge.assemblyHash)
            diagnostics.push_back({"Runtime.Launch.NativeScriptsMismatch",
                "The compiled game code does not match the verified scripts.",
                "scripts.native-library"});
        nativeScriptLibrary = native->second;
    }
    std::vector<Play::ArtifactIdentity> launchArtifacts{
        launch.scriptAssemblyManifest,
        launch.scriptReferenceManifest, launch.behaviors,
        launch.namedActions, launch.capabilities};
    if (nativeScriptLibrary.empty())
    {
        launchArtifacts.push_back(launch.scriptAssembly);
        launchArtifacts.push_back(launch.scriptRuntimeConfig);
    }
    const auto verifyContent = [&](const Play::ArtifactIdentity& identity)
    {
        if (!envelope.contentPack)
        {
            launchArtifacts.push_back(identity);
            return;
        }
        // Bind the canonical identity before decoding. ContentPack verifies
        // the bytes against this digest when the object is read.
        const auto it = envelope.artifacts.find(identity.logicalId);
        if (it == envelope.artifacts.end() || !envelope.contentPack->Owns(it->second) ||
            !Play::IsSha256(identity.hash) || it->second.filename() != identity.hash.substr(7) + ".json")
            diagnostics.push_back({"Runtime.Content.BindingMismatch",
                "A packed object does not match the launch manifest.", identity.logicalId});
    };
    verifyContent(launch.scene);
    for (const auto& scene : launch.otherScenes) verifyContent(scene.artifact);
    if (hasInput) verifyContent(launch.input);
    if (hasUi) verifyContent(launch.uiSet);
    if (!launch.audioSet.logicalId.empty()) verifyContent(launch.audioSet);
    if (launch.schemaVersion >= 3)
    {
        launchArtifacts.push_back(launch.behaviorModules);
        launchArtifacts.push_back(launch.behaviorArtifacts);
    }
    if (launch.schemaVersion == 4) launchArtifacts.push_back(launch.apiOperations);
    static_cast<void>(RuntimeArtifactSession::VerifyFiles(
        envelope.artifacts, launchArtifacts, diagnostics));
    const Play::ArtifactIdentity bridge{launch.runtimeBridge.logicalReferenceId,
                                        launch.runtimeBridge.assemblyHash};
    if (nativeScriptLibrary.empty())
        static_cast<void>(RuntimeArtifactSession::VerifyFiles(
            envelope.artifacts, {bridge}, diagnostics));
}

void VerifyPackage(const Play::ResolvedLocalLaunchEnvelope& envelope,
    const Play::CanonicalRuntimeLaunchManifest& launch,
    std::vector<Play::RuntimeDiagnostic>& diagnostics,
    RuntimeGameplayResultContext& result)
{
    const auto packageCurrentPath = envelope.artifacts.find("packages.current");
    const auto packageManifestPath = envelope.artifacts.find("packages.generation-manifest");
    const auto generationLockPath = envelope.artifacts.find("packages.generation-lock");
    const auto trackedLockPath = envelope.artifacts.find("packages.tracked-lock");
    Json packageCurrent;
    Json packageManifest;
    try
    {
        if (packageCurrentPath == envelope.artifacts.end() ||
            packageManifestPath == envelope.artifacts.end() ||
            generationLockPath == envelope.artifacts.end() ||
            trackedLockPath == envelope.artifacts.end())
            throw std::runtime_error("package generation paths are incomplete");
        packageCurrent = Json::parse(RuntimeLaunchSession::ReadFile(packageCurrentPath->second));
        packageManifest = Json::parse(RuntimeLaunchSession::ReadFile(packageManifestPath->second));
        // Gameplay rules live in the project's own compiled scripts.
        result.collectibleImplementation = "project-scripts";
        if (packageCurrent.value("schemaVersion", -1) != 1 ||
            packageCurrent.value("generationId", std::string{}) !=
                launch.packageGeneration.logicalId ||
            packageCurrent.value("generationHash", std::string{}) !=
                launch.packageGeneration.hash ||
            packageCurrent.value("graphHash", std::string{}) != launch.packageGraphHash ||
            packageCurrent.value("projectHash", std::string{}) != launch.projectHash ||
            packageManifest.value("generationId", std::string{}) !=
                launch.packageGeneration.logicalId ||
            packageManifest.value("generationHash", std::string{}) !=
                launch.packageGeneration.hash ||
            Play::Sha256Bytes(RuntimeLaunchSession::ReadFile(packageManifestPath->second)) !=
                packageCurrent.value("generationManifestHash", std::string{}) ||
            RuntimeLaunchSession::ReadFile(generationLockPath->second) !=
                RuntimeLaunchSession::ReadFile(trackedLockPath->second))
            throw std::runtime_error("package generation identity or tracked lock mismatch");
    }
    catch (const std::exception& error)
    {
        diagnostics.push_back({"Runtime.Package.GenerationMismatch",
            error.what(), "packages.current"});
    }
}
} // namespace

std::optional<RuntimePlayError> RuntimeArtifactSession::Load(
    const Play::ResolvedLocalLaunchEnvelope& envelope,
    std::vector<Play::RuntimeDiagnostic>& diagnostics,
    RuntimeGameplayResultContext& result, RuntimePlayArtifacts& artifacts)
{
    auto manifestResult = Play::ParseCanonicalManifest(
        RuntimeLaunchSession::ReadFile(envelope.canonicalManifestPath), envelope.canonicalManifestHash);
    if (!manifestResult.Succeeded() ||
        manifestResult.manifest->playSessionId != envelope.playSessionId)
    {
        diagnostics.insert(diagnostics.end(),
            manifestResult.diagnostics.begin(), manifestResult.diagnostics.end());
        return RuntimePlayError{"Runtime.Launch.ManifestInvalid",
            "Canonical runtime launch manifest validation failed.", "LaunchValidationFailure", false};
    }
    artifacts.launch = std::move(*manifestResult.manifest);
    const auto& launch = artifacts.launch;
    result.scenarioIdentity = launch.projectId;
    result.packageGenerationId = launch.packageGeneration.logicalId;
    result.packageGenerationHash = launch.packageGeneration.hash;
    result.packageGraphHash = launch.packageGraphHash;
    VerifyDependencies(envelope, launch, diagnostics, artifacts.nativeScriptLibrary);
    VerifyPackage(envelope, launch, diagnostics, result);
    if (!diagnostics.empty())
        return RuntimePlayError{diagnostics.front().code, diagnostics.front().message,
            "DependencyFailure", false};

    const bool hasInput = !launch.input.logicalId.empty();
    const bool hasUi = launch.schemaVersion >= 2 && !launch.uiSet.logicalId.empty();
    auto sceneResult = Play::LoadRuntimeSceneArtifact(
        envelope.artifacts.at(launch.scene.logicalId), envelope.contentPack.get());
    auto inputResult = hasInput
        ? Play::LoadRuntimeInputMapArtifact(envelope.artifacts.at(launch.input.logicalId), envelope.contentPack.get())
        : Play::ArtifactLoadResult<Play::RuntimeInputMapArtifact>{
              Play::RuntimeInputMapArtifact{}, {}};
    auto uiResult = hasUi
        ? Play::LoadRuntimeUiSetArtifact(envelope.artifacts.at(launch.uiSet.logicalId), envelope.contentPack.get())
        : Play::ArtifactLoadResult<Play::RuntimeUiSetArtifact>{};
    if (!sceneResult.Succeeded() || !inputResult.Succeeded() ||
        (hasUi && !uiResult.Succeeded()))
    {
        for (const auto* errors : {&sceneResult.diagnostics, &inputResult.diagnostics, &uiResult.diagnostics})
            diagnostics.insert(diagnostics.end(), errors->begin(), errors->end());
        return RuntimePlayError{"Runtime.Play.ArtifactLoadFailed",
            "Runtime scene, input, or UI artifact failed strict loading.", "ArtifactFailure", false};
    }
    artifacts.scene = std::move(*sceneResult.value);
    artifacts.scenes.push_back({launch.sceneName, artifacts.scene});
    for (const auto& scene : launch.otherScenes)
    {
        auto loaded = Play::LoadRuntimeSceneArtifact(
            envelope.artifacts.at(scene.artifact.logicalId), envelope.contentPack.get());
        if (!loaded.Succeeded())
        {
            diagnostics.insert(diagnostics.end(), loaded.diagnostics.begin(), loaded.diagnostics.end());
            return RuntimePlayError{"Runtime.Play.ArtifactLoadFailed",
                "The runtime artifact of scene \"" + scene.name + "\" failed strict loading.",
                "ArtifactFailure", false};
        }
        artifacts.scenes.push_back({scene.name, std::move(*loaded.value)});
    }
    artifacts.input = std::move(*inputResult.value);
    artifacts.ui = std::move(uiResult.value);
    if (!launch.audioSet.logicalId.empty())
    {
        auto audioResult = Play::LoadRuntimeAudioSetArtifact(
            envelope.artifacts.at(launch.audioSet.logicalId), envelope.contentPack.get());
        if (!audioResult.Succeeded())
        {
            diagnostics.insert(diagnostics.end(),
                audioResult.diagnostics.begin(), audioResult.diagnostics.end());
            return RuntimePlayError{"Runtime.Play.ArtifactLoadFailed",
                "The game's sound banks failed strict loading.", "ArtifactFailure", false};
        }
        artifacts.audio = std::move(audioResult.value);
    }
    return std::nullopt;
}

} // namespace SagaRuntimeApp
