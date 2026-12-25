// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "RuntimeHost.h"

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace SagaRuntimeApp
{

struct RuntimeGameplayResultContext;

/// A scene the running game can switch to.
struct RuntimePlayScene
{
    std::string name; ///< Scene file name without its extension; may be empty.
    SagaRuntime::Play::RuntimeSceneArtifact artifact;
};

struct RuntimePlayArtifacts
{
    SagaRuntime::Play::CanonicalRuntimeLaunchManifest launch;
    /// The scene being played.
    SagaRuntime::Play::RuntimeSceneArtifact scene;
    /// Every scene of the project, the one the game starts in first.
    std::vector<RuntimePlayScene> scenes;
    SagaRuntime::Play::RuntimeInputMapArtifact input;
    std::optional<SagaRuntime::Play::RuntimeUiSetArtifact> ui;
    /// The sound banks; none for a game without sound.
    std::optional<SagaRuntime::Play::RuntimeAudioSetArtifact> audio;
    std::filesystem::path nativeScriptLibrary;
};

class RuntimeArtifactSession final
{
public:
    [[nodiscard]] static std::optional<RuntimePlayError> Load(
        const SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope,
        std::vector<SagaRuntime::Play::RuntimeDiagnostic>& diagnostics,
        RuntimeGameplayResultContext& result, RuntimePlayArtifacts& artifacts);
    [[nodiscard]] static bool VerifyFiles(
        const std::map<std::string, std::filesystem::path>& paths,
        const std::vector<SagaRuntime::Play::ArtifactIdentity>& identities,
        std::vector<SagaRuntime::Play::RuntimeDiagnostic>& diagnostics);
};

} // namespace SagaRuntimeApp
