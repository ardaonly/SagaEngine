// SPDX-License-Identifier: MPL-2.0
/// @file EditorAuthoringSpineTestsSupport.h
/// @brief The fixtures and helpers the tests split out of EditorAuthoringSpineTests.cpp share.

#pragma once

#include "SagaEditor/Authoring/EditorShellCustomizationReport.h"
#include "SagaEditor/Authoring/ProjectBrowserWorkflowView.h"
#include "SagaEditor/Authoring/ProjectReadinessView.h"
#include "TestSourceRoot.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace EditorAuthoringSpineTestsSupport
{
using namespace SagaEditor::Authoring;

namespace fs = std::filesystem;

[[nodiscard]] inline fs::path MakeTempRoot(const std::string& name)
{
    const auto stamp =
        std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path root = fs::temp_directory_path() /
        ("saga_editor_authoring_" + name + "_" + std::to_string(stamp));
    fs::remove_all(root);
    fs::create_directories(root);
    return root;
}

inline void WriteFile(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::trunc | std::ios::binary);
    output << text;
}

[[nodiscard]] inline fs::path WriteProject(const fs::path& root)
{
    const fs::path manifest = root / "MultiplayerSandbox.sagaproj";
    WriteFile(manifest, R"({
  "schemaVersion": 0,
  "projectId": "multiplayer-sandbox",
  "displayName": "MultiplayerSandbox",
  "paths": {
    "diagnostics": "Diagnostics",
    "generatedReports": "Build/Reports"
  },
  "scriptFolders": [
    { "id": "scripts", "path": "Scripts" }
  ],
  "launchProfiles": [
    { "id": "local-server-headless", "path": "launch_profiles.json" }
  ],
  "packageProfiles": [
    { "id": "server", "path": "package_profiles.json" }
  ],
  "unknownFullValidationField": { "ownedBy": "SagaProjectKit" }
})");
    return manifest;
}

} // namespace EditorAuthoringSpineTestsSupport
