// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "RuntimeHost.h"

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>
#include <nlohmann/json_fwd.hpp>

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace SagaRuntimeApp
{

struct RuntimeLaunchReadResult final
{
    SagaRuntime::Play::ResolvedLocalLaunchEnvelope envelope;
    std::vector<SagaRuntime::Play::RuntimeDiagnostic> diagnostics;
};

class RuntimeLaunchSession final
{
public:
    /// Several player windows share one envelope. With an output tag, this one
    /// keeps its own result, startup record and log beside the server's.
    [[nodiscard]] static RuntimeLaunchReadResult ReadEnvelope(
        const std::filesystem::path& path, const std::string& outputTag = {});
    [[nodiscard]] static bool ConfigureExportRun(
        SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope, const std::string& exportRunId);
    [[nodiscard]] static std::optional<RuntimePlayError> PublishReady(
        const SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope);
    [[nodiscard]] static std::string ReadFile(const std::filesystem::path& path);
    [[nodiscard]] static bool WriteJson(const std::filesystem::path& path,
                                        const nlohmann::json& value);
    [[nodiscard]] static bool VerifyFile(
        const std::map<std::string, std::filesystem::path>& paths,
        const SagaRuntime::Play::ArtifactIdentity& identity,
        std::vector<SagaRuntime::Play::RuntimeDiagnostic>& diagnostics);
};

} // namespace SagaRuntimeApp
