// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Diagnostics/EditorDiagnostic.h"
#include "SagaEditor/Project/SagaProjectKitClient.h"

namespace SagaEditor
{
// A static observation, never a launch guarantee or a publish gate.
// Local callers retain paths for inspection. Reports omit paths and raw metadata.
struct ToolchainCheck
{
    std::string component;
    EditorDiagnosticSeverity severity = EditorDiagnosticSeverity::Info;
    std::filesystem::path path;
    std::string code;
    std::string message;
    std::string suggestion;
};

struct EnvironmentHealth
{
    ManagedToolResolutionMode resolution = ManagedToolResolutionMode::Unresolved;
    std::string rid;
    std::string runtimeVersion;
    std::vector<ToolchainCheck> checks;

    [[nodiscard]] EditorDiagnosticSeverity Severity() const noexcept;
    [[nodiscard]] std::string ToJson() const;
    [[nodiscard]] std::string ToText() const;
};

/// Inspect only the supplied editor context. No process, network or repair.
[[nodiscard]] EnvironmentHealth InspectToolchain(const EditorToolchainPaths& paths);
/// Use the same discovery rules as project creation and the script clients.
[[nodiscard]] EnvironmentHealth DiagnoseToolchain(
    const std::filesystem::path& productExecutable = {});
} // namespace SagaEditor
