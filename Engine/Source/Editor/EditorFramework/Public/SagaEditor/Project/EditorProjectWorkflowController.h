// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Project/SagaProjectKitClient.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace SagaEditor
{

class EditorDocumentWorkspace;

struct ProjectCreationPrompt
{
    std::string displayName;
    std::filesystem::path destination;
    ProjectTemplateId templateId{};
};

enum class DirtyDocumentDecision
{
    SaveAll,
    Discard,
    Cancel,
};

/// What to do with unsaved edits found after Saga ended without saving.
enum class RecoveryDecision
{
    Recover,
    Discard,
    Later,  ///< keep the recovery copies and ask again next time
};

enum class ProjectWorkflowOutcome
{
    Completed,
    Cancelled,
    Failed,
};

struct ProjectWorkflowPrompts
{
    std::function<std::optional<std::filesystem::path>()> chooseExistingProject;
    std::function<std::optional<ProjectCreationPrompt>()> requestNewProject;
    std::function<DirtyDocumentDecision(const std::vector<std::string>&)>
        confirmDirtyDocuments;
    std::function<RecoveryDecision(const std::vector<std::string>&)>
        confirmRecovery;
    /// Runs once a new project is made and open, before it is shown, such as
    /// to put Sagox in its first scene. Not a prompt: it asks nothing.
    std::function<void(EditorDocumentWorkspace&, ProjectTemplateId)>
        prepareNewProject;
    std::function<void(const std::string&)> reportRecoveryProblem;
};

/// Coordinates project replacement decisions without owning UI or toolkit state.
class EditorProjectWorkflowController
{
public:
    EditorProjectWorkflowController(EditorDocumentWorkspace& workspace,
                                    ProjectWorkflowPrompts prompts);

    [[nodiscard]] ProjectWorkflowOutcome CanClose();
    [[nodiscard]] ProjectWorkflowOutcome OpenProjectPrompted();
    [[nodiscard]] ProjectWorkflowOutcome CreateStarterArenaPrompted();
    [[nodiscard]] ProjectWorkflowOutcome CreateProjectPrompted();
    /// After a project opens: if the last session left unsaved edits, asks
    /// whether to bring them back. Returns true when edits were recovered.
    bool OfferRecovery();

private:
    [[nodiscard]] ProjectWorkflowOutcome PrepareWorkspaceReplacement();

    EditorDocumentWorkspace& workspace_;
    ProjectWorkflowPrompts prompts_;
};

} // namespace SagaEditor
