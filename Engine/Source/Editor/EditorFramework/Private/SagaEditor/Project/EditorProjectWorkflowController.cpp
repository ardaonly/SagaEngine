// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Project/EditorProjectWorkflowController.h"

#include "SagaEditor/Project/SagaProjectKitClient.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <utility>

namespace SagaEditor
{

EditorProjectWorkflowController::EditorProjectWorkflowController(
    EditorDocumentWorkspace& workspace,
    ProjectWorkflowPrompts prompts)
    : workspace_(workspace)
    , prompts_(std::move(prompts))
{}

ProjectWorkflowOutcome
EditorProjectWorkflowController::PrepareWorkspaceReplacement()
{
    const auto dirty = workspace_.DirtyDocumentIds();
    if (dirty.empty())
    {
        return ProjectWorkflowOutcome::Completed;
    }
    if (!prompts_.confirmDirtyDocuments)
    {
        return ProjectWorkflowOutcome::Cancelled;
    }

    switch (prompts_.confirmDirtyDocuments(dirty))
    {
    case DirtyDocumentDecision::SaveAll:
        return workspace_.SaveAll() ?
            ProjectWorkflowOutcome::Completed :
            ProjectWorkflowOutcome::Failed;
    case DirtyDocumentDecision::Discard:
        // The edits are dropped on purpose: do not offer them again later.
        if (!workspace_.DiscardDirtyRecoveryCopies() && prompts_.reportRecoveryProblem)
            prompts_.reportRecoveryProblem("Some recovery copies could not be removed. "
                "Saga may offer those changes again next time.");
        return ProjectWorkflowOutcome::Completed;
    case DirtyDocumentDecision::Cancel:
        return ProjectWorkflowOutcome::Cancelled;
    }
    return ProjectWorkflowOutcome::Cancelled;
}

bool EditorProjectWorkflowController::OfferRecovery()
{
    const auto recoverable = workspace_.RecoverableDocumentIds();
    if (recoverable.empty() || !prompts_.confirmRecovery)
        return false;
    switch (prompts_.confirmRecovery(recoverable))
    {
    case RecoveryDecision::Recover:
        if (workspace_.RecoverUnsavedChanges()) return true;
        if (prompts_.reportRecoveryProblem)
            prompts_.reportRecoveryProblem("Some changes could not be recovered. "
                "Check the files and their copies in .saga/user/recovery before editing.");
        return false;
    case RecoveryDecision::Discard:
        if (!workspace_.DiscardRecoveryCopies() && prompts_.reportRecoveryProblem)
            prompts_.reportRecoveryProblem("Some recovery copies changed or could not be removed. "
                "Check .saga/user/recovery before editing.");
        return false;
    case RecoveryDecision::Later:
        return false;
    }
    return false;
}

ProjectWorkflowOutcome EditorProjectWorkflowController::CanClose()
{
    return PrepareWorkspaceReplacement();
}

ProjectWorkflowOutcome EditorProjectWorkflowController::OpenProjectPrompted()
{
    if (!prompts_.chooseExistingProject)
    {
        return ProjectWorkflowOutcome::Cancelled;
    }
    const auto selected = prompts_.chooseExistingProject();
    if (!selected)
    {
        return ProjectWorkflowOutcome::Cancelled;
    }
    const auto readiness = PrepareWorkspaceReplacement();
    if (readiness != ProjectWorkflowOutcome::Completed)
    {
        return readiness;
    }
    if (workspace_.OpenProject(*selected))
        return ProjectWorkflowOutcome::Completed;
    workspace_.RestoreDiscardedRecoveryCopies();
    return ProjectWorkflowOutcome::Failed;
}

ProjectWorkflowOutcome
EditorProjectWorkflowController::CreateStarterArenaPrompted()
{
    return CreateProjectPrompted();
}

ProjectWorkflowOutcome
EditorProjectWorkflowController::CreateProjectPrompted()
{
    if (!prompts_.requestNewProject)
    {
        return ProjectWorkflowOutcome::Cancelled;
    }
    const auto prompt = prompts_.requestNewProject();
    if (!prompt)
    {
        return ProjectWorkflowOutcome::Cancelled;
    }
    const auto readiness = PrepareWorkspaceReplacement();
    if (readiness != ProjectWorkflowOutcome::Completed)
    {
        return readiness;
    }
    const auto request = MakeProjectTemplateRequest(
        prompt->templateId, prompt->destination, prompt->displayName);
    if (!workspace_.CreateProject(request).passed)
    {
        workspace_.RestoreDiscardedRecoveryCopies();
        return ProjectWorkflowOutcome::Failed;
    }
    if (prompts_.prepareNewProject)
        prompts_.prepareNewProject(workspace_, prompt->templateId);
    return ProjectWorkflowOutcome::Completed;
}

} // namespace SagaEditor
