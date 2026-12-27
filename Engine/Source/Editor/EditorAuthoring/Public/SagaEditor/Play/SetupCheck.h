// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/Diagnostics/EditorDiagnostic.h"
#include "SagaEditor/Project/SagaProjectKitClient.h"

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace SagaEditor
{
/// Setup check: does a new creator's first hour work on this machine? It
/// looks at the installed tools, then does what a creator does first, in the
/// folder they would use: creates a project from the first-game template,
/// opens it, builds it and plays it headless for a moment, and deletes it.
/// Each step that fails says what to do, so a broken install shows up here
/// and not as a strange error in front of someone new.
inline constexpr const char* kSetupCheckDiagnosticSource = "setup";

struct SetupCheckRequest
{
    /// Saga (the editor); its folder holds the installed tools.
    std::filesystem::path productExecutable;
    /// SagaRuntime, which plays the test project.
    std::filesystem::path runtimeExecutable;
    /// Where creators keep projects; Documents/Saga Projects when empty.
    std::filesystem::path projectsFolder;
    std::chrono::milliseconds playFor{1500};
    /// Creating the project; building and starting the game come on top.
    std::chrono::minutes toolTimeout{2};
    /// Leave the test project in place to look at it afterwards.
    bool keepProject = false;
    /// Stop after the folder step: no project is created.
    bool quick = false;
    /// For tests: the project tool. Empty means SagaProjectKit.
    std::shared_ptr<IProjectToolClient> projectTool;
};

struct SetupCheckStep
{
    std::string id;     ///< text, tools, folder, create, play
    std::string title;  ///< What the step tried, in a few words.
    bool passed = false;
    bool skipped = false;
    std::vector<EditorDiagnostic> problems;
    /// What to do when it failed, in plain words.
    std::string fix;
};

struct SetupCheckReport
{
    std::vector<SetupCheckStep> steps;
    std::filesystem::path testProject;

    /// Every step that ran passed.
    [[nodiscard]] bool Clean() const noexcept;
    [[nodiscard]] std::string ToText() const;
    [[nodiscard]] std::string ToJson() const;
};

/// Documents/Saga Projects for this user, as the new-project dialog offers.
[[nodiscard]] std::filesystem::path DefaultProjectsFolder();

/// Runs the steps in order and stops at the first one that fails, since
/// each needs the one before it. Blocks until the test game has stopped.
[[nodiscard]] SetupCheckReport CheckSetup(const SetupCheckRequest& request);

} // namespace SagaEditor
