// SPDX-License-Identifier: MPL-2.0
/// @file CollaborationModel.cpp
/// @brief Local/offline collaboration metadata model implementation.

#include "SagaCollaboration/CollaborationModel.hpp"
#include "SagaCollaboration/CollaborationModelDetail.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <utility>
namespace SagaCollaboration
{
using namespace CollaborationModelDetail;

const char* ToString(CollaborationArtifactKind kind) noexcept
{
    switch (kind)
    {
    case CollaborationArtifactKind::ProjectMetadata:
        return "ProjectMetadata";
    case CollaborationArtifactKind::SagaScriptArtifactReview:
        return "SagaScriptArtifactReview";
    case CollaborationArtifactKind::PatchEvaluationReview:
        return "PatchEvaluationReview";
    case CollaborationArtifactKind::DiagnosticsReview:
        return "DiagnosticsReview";
    case CollaborationArtifactKind::Notes:
        return "Notes";
    case CollaborationArtifactKind::Unsupported:
        return "Unsupported";
    }
    return "Unsupported";
}

const char* ToString(CollaborationOperationKind kind) noexcept
{
    switch (kind)
    {
    case CollaborationOperationKind::ReviewPatchEvaluation:
        return "ReviewPatchEvaluation";
    case CollaborationOperationKind::MarkArtifactReviewed:
        return "MarkArtifactReviewed";
    case CollaborationOperationKind::AddNote:
        return "AddNote";
    case CollaborationOperationKind::ResolveNote:
        return "ResolveNote";
    case CollaborationOperationKind::AcknowledgeDiagnostic:
        return "AcknowledgeDiagnostic";
    case CollaborationOperationKind::CursorPresenceMoved:
        return "CursorPresenceMoved";
    case CollaborationOperationKind::Unsupported:
        return "Unsupported";
    }
    return "Unsupported";
}

const char* ToString(CollaborationTransactionStatus status) noexcept
{
    switch (status)
    {
    case CollaborationTransactionStatus::Accepted:
        return "Accepted";
    case CollaborationTransactionStatus::Rejected:
        return "Rejected";
    }
    return "Rejected";
}

const char* ToString(CollaborationConflictCategory category) noexcept
{
    switch (category)
    {
    case CollaborationConflictCategory::SamePatchEvaluationReviewedByMultipleActors:
        return "SamePatchEvaluationReviewedByMultipleActors";
    case CollaborationConflictCategory::StaleSourceHash:
        return "StaleSourceHash";
    case CollaborationConflictCategory::MissingTargetArtifact:
        return "MissingTargetArtifact";
    case CollaborationConflictCategory::UnsupportedOperation:
        return "UnsupportedOperation";
    case CollaborationConflictCategory::OutOfOrderOperation:
        return "OutOfOrderOperation";
    case CollaborationConflictCategory::UnknownActor:
        return "UnknownActor";
    case CollaborationConflictCategory::LockedArtifact:
        return "LockedArtifact";
    }
    return "UnsupportedOperation";
}

const char* ToString(CollaborationTargetKind kind) noexcept
{
    switch (kind)
    {
    case CollaborationTargetKind::ArtifactPath:
        return "ArtifactPath";
    case CollaborationTargetKind::BehaviorId:
        return "BehaviorId";
    case CollaborationTargetKind::NodeId:
        return "NodeId";
    case CollaborationTargetKind::SourceSpan:
        return "SourceSpan";
    case CollaborationTargetKind::PatchReport:
        return "PatchReport";
    case CollaborationTargetKind::DiagnosticId:
        return "DiagnosticId";
    case CollaborationTargetKind::Unsupported:
        return "Unsupported";
    }
    return "Unsupported";
}

const char* ToString(PersistentLockStatus status) noexcept
{
    switch (status)
    {
    case PersistentLockStatus::Active:
        return "Active";
    case PersistentLockStatus::Released:
        return "Released";
    case PersistentLockStatus::Stale:
        return "Stale";
    case PersistentLockStatus::Conflict:
        return "Conflict";
    }
    return "Conflict";
}

const char* ToString(ArtifactCommentStatus status) noexcept
{
    switch (status)
    {
    case ArtifactCommentStatus::Open:
        return "Open";
    case ArtifactCommentStatus::Resolved:
        return "Resolved";
    case ArtifactCommentStatus::Reopened:
        return "Reopened";
    }
    return "Open";
}

const char* ToString(ReviewRequestStatus status) noexcept
{
    switch (status)
    {
    case ReviewRequestStatus::Requested:
        return "Requested";
    case ReviewRequestStatus::InReview:
        return "InReview";
    case ReviewRequestStatus::ApprovedMetadataOnly:
        return "ApprovedMetadataOnly";
    case ReviewRequestStatus::Rejected:
        return "Rejected";
    case ReviewRequestStatus::Blocked:
        return "Blocked";
    case ReviewRequestStatus::Stale:
        return "Stale";
    case ReviewRequestStatus::Superseded:
        return "Superseded";
    }
    return "Blocked";
}

const char* ToString(TeamRole role) noexcept
{
    switch (role)
    {
    case TeamRole::Owner:
        return "Owner";
    case TeamRole::Programmer:
        return "Programmer";
    case TeamRole::Designer:
        return "Designer";
    case TeamRole::Artist:
        return "Artist";
    case TeamRole::QA:
        return "QA";
    case TeamRole::Unknown:
        return "Unknown";
    }
    return "Unknown";
}

const char* ToString(DangerousOperationKind operation) noexcept
{
    switch (operation)
    {
    case DangerousOperationKind::DeleteScene:
        return "DeleteScene";
    case DangerousOperationKind::DeleteBehaviorSource:
        return "DeleteBehaviorSource";
    case DangerousOperationKind::ChangePackageProfile:
        return "ChangePackageProfile";
    case DangerousOperationKind::OverrideLock:
        return "OverrideLock";
    case DangerousOperationKind::ApprovePublishGate:
        return "ApprovePublishGate";
    case DangerousOperationKind::ModifyRuntimeBindingMetadataManually:
        return "ModifyRuntimeBindingMetadataManually";
    case DangerousOperationKind::Unknown:
        return "Unknown";
    }
    return "Unknown";
}

const char* ToString(DangerousOperationCheckStatus status) noexcept
{
    switch (status)
    {
    case DangerousOperationCheckStatus::AllowedByLocalMetadata:
        return "AllowedByLocalMetadata";
    case DangerousOperationCheckStatus::BlockedByLocalMetadata:
        return "BlockedByLocalMetadata";
    case DangerousOperationCheckStatus::UnknownActor:
        return "UnknownActor";
    case DangerousOperationCheckStatus::UnknownOperation:
        return "UnknownOperation";
    }
    return "BlockedByLocalMetadata";
}

bool IsValid(const CollaborationActor& actor) noexcept
{
    return !actor.actorId.empty();
}

bool IsValid(const WorkspaceIdentity& identity) noexcept
{
    return identity.schemaVersion == 0 &&
           !identity.workspaceId.empty() &&
           !identity.actorId.empty();
}

bool IsValid(const CollaborationWorkspaceState& state) noexcept
{
    return state.schemaVersion == 1 &&
           state.tool == "SagaCollaboration" &&
           state.command == "workspace-state" &&
           !state.workspaceId.empty() &&
           !state.projectId.empty();
}

bool IsLockableArtifactKind(CollaborationArtifactKind kind) noexcept
{
    return kind == CollaborationArtifactKind::SagaScriptArtifactReview ||
           kind == CollaborationArtifactKind::PatchEvaluationReview ||
           kind == CollaborationArtifactKind::DiagnosticsReview ||
           kind == CollaborationArtifactKind::Notes;
}

bool IsSemanticTransactionOperation(CollaborationOperationKind operation) noexcept
{
    return operation == CollaborationOperationKind::ReviewPatchEvaluation ||
           operation == CollaborationOperationKind::MarkArtifactReviewed ||
           operation == CollaborationOperationKind::AddNote ||
           operation == CollaborationOperationKind::ResolveNote ||
           operation == CollaborationOperationKind::AcknowledgeDiagnostic;
}

bool IsReviewApprovalMetadataOnly(ReviewRequestStatus status) noexcept
{
    return status == ReviewRequestStatus::ApprovedMetadataOnly;
}

std::string MakeArtifactResourceId(CollaborationArtifactKind kind, const std::string& path)
{
    return std::string(ToString(kind)) + ":" + path;
}

std::string MakeTargetResourceId(const CollaborationTarget& target)
{
    switch (target.kind)
    {
    case CollaborationTargetKind::ArtifactPath:
        return "artifact:" + target.artifactPath;
    case CollaborationTargetKind::BehaviorId:
        return "behavior:" + target.behaviorId;
    case CollaborationTargetKind::NodeId:
        return "node:" + target.nodeId;
    case CollaborationTargetKind::SourceSpan:
        return "source:" + target.sourcePath + ":" +
               std::to_string(target.startByte) + "-" +
               std::to_string(target.endByte);
    case CollaborationTargetKind::PatchReport:
        return "patch-report:" + target.reportPath;
    case CollaborationTargetKind::DiagnosticId:
        return "diagnostic:" + target.diagnosticId;
    case CollaborationTargetKind::Unsupported:
        return "unsupported";
    }
    return "unsupported";
}

std::string MakeLocalWorkspaceSessionId(
    const SagaShared::Workspace::WorkspaceDescriptor& workspace,
    const CollaborationActor& actor)
{
    return "local-workspace:" + workspace.workspaceId + ":" + actor.actorId;
}

WorkspaceIdentity MakeWorkspaceIdentity(
    const SagaShared::Workspace::WorkspaceDescriptor& workspace,
    const CollaborationActor& actor,
    std::string createdByTool)
{
    WorkspaceIdentity identity;
    identity.schemaVersion = 0;
    identity.workspaceId = workspace.workspaceId;
    identity.actorId = actor.actorId;
    identity.displayName = actor.displayName;
    identity.rolePlaceholder = actor.rolePlaceholder;
    identity.createdByTool = std::move(createdByTool);
    return identity;
}

LocalWorkspaceSession MakeLocalWorkspaceSession(
    const SagaShared::Workspace::WorkspaceDescriptor& workspace,
    CollaborationActor actor)
{
    LocalWorkspaceSession session;
    session.sessionId = MakeLocalWorkspaceSessionId(workspace, actor);
    session.workspaceId = workspace.workspaceId;
    session.projectId = workspace.projectId;
    session.actor = std::move(actor);
    session.readOnlyMetadataMode = true;
    return session;
}

} // namespace SagaCollaboration
