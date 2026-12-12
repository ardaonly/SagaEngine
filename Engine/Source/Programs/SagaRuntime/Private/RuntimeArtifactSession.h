// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "RuntimeHost.h"

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <filesystem>
#include <map>
#include <optional>
#include <vector>

namespace SagaRuntimeApp
{

struct RuntimeGameplayResultContext;

struct RuntimePlayArtifacts
{
    SagaRuntime::Play::CanonicalRuntimeLaunchManifest launch;
    SagaRuntime::Play::RuntimeSceneArtifact scene;
    SagaRuntime::Play::RuntimeInputMapArtifact input;
    std::optional<SagaRuntime::Play::RuntimeUiSetArtifact> ui;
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
