// SPDX-License-Identifier: MPL-2.0
/// @file CollaborationModelReviews.cpp
/// @brief Locks, comments, reviews, dangerous-operation and role checks, and the
///        transaction, conflict and team room reports.

#include "SagaCollaboration/CollaborationModel.hpp"
#include "SagaCollaboration/CollaborationModelDetail.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <utility>
namespace SagaCollaboration
{
using namespace CollaborationModelDetail;

namespace
{

[[nodiscard]] Json LockToJson(const SagaShared::Collaboration::ResourceLock& lock)
{
    return Json{
        {"lockId", lock.lockId},
        {"resourceId", lock.resourceId},
        {"actorId", lock.participant.value},
        {"reason", lock.reason},
        {"revocable", lock.revocable},
        {"expiresAtUnixMs", lock.expiresAtUnixMs},
    };
}

[[nodiscard]] Json TransactionToJson(const SemanticTransaction& transaction)
{
    Json value{
        {"sequence", transaction.sequence},
        {"operationId", transaction.operationId},
        {"actorId", transaction.actorId},
        {"targetArtifactKind", ToString(transaction.targetArtifactKind)},
        {"targetPath", transaction.targetPath},
        {"operationKind", ToString(transaction.operationKind)},
        {"payload", transaction.payload},
        {"status", ToString(transaction.status)},
    };
    if (transaction.baseSourceHash.has_value())
    {
        value["baseSourceHash"] = *transaction.baseSourceHash;
    }
    return value;
}

[[nodiscard]] Json ConflictToJson(const CollaborationConflict& conflict)
{
    return Json{
        {"conflictId", conflict.conflictId},
        {"category", ToString(conflict.category)},
        {"operationId", conflict.operationId},
        {"actorId", conflict.actorId},
        {"targetArtifactKind", ToString(conflict.targetArtifactKind)},
        {"targetPath", conflict.targetPath},
        {"reason", conflict.reason},
    };
}

[[nodiscard]] Json ArtifactToJson(const CollaborationArtifactRecord& artifact)
{
    return Json{
        {"targetArtifactKind", ToString(artifact.kind)},
        {"targetPath", artifact.path},
        {"sourceHash", artifact.sourceHash},
        {"reviewStatus", artifact.reviewStatus},
    };
}

[[nodiscard]] Json TargetToJson(const CollaborationTarget& target)
{
    return Json{
        {"kind", ToString(target.kind)},
        {"artifactPath", target.artifactPath},
        {"behaviorId", target.behaviorId},
        {"nodeId", target.nodeId},
        {"sourcePath", target.sourcePath},
        {"startByte", target.startByte},
        {"endByte", target.endByte},
        {"reportPath", target.reportPath},
        {"diagnosticId", target.diagnosticId},
        {"resourceId", MakeTargetResourceId(target)},
    };
}

[[nodiscard]] Json PersistentLockToJson(const PersistentArtifactLock& lock)
{
    return Json{
        {"sequence", lock.sequence},
        {"status", ToString(lock.status)},
        {"lock", LockToJson(lock.lock)},
        {"target", TargetToJson(lock.target)},
    };
}

[[nodiscard]] Json CommentToJson(const ArtifactComment& comment)
{
    return Json{
        {"sequence", comment.sequence},
        {"commentId", comment.commentId},
        {"threadId", comment.threadId},
        {"authorActorId", comment.authorActorId},
        {"status", ToString(comment.status)},
        {"target", TargetToJson(comment.target)},
        {"body", comment.body},
    };
}

[[nodiscard]] Json ReviewToJson(const ReviewRequest& review)
{
    Json reviewers = Json::array();
    for (const std::string& actorId : review.requestedReviewerActorIds)
    {
        reviewers.push_back(actorId);
    }

    return Json{
        {"sequence", review.sequence},
        {"reviewId", review.reviewId},
        {"requesterActorId", review.requesterActorId},
        {"requestedReviewerActorIds", reviewers},
        {"status", ToString(review.status)},
        {"target", TargetToJson(review.target)},
        {"patchDiffReportPath", review.patchDiffReportPath},
        {"patchReviewReportPath", review.patchReviewReportPath},
        {"patchApplyReportPath", review.patchApplyReportPath},
        {"expectedSourceHash", review.expectedSourceHash},
        {"actualSourceHash", review.actualSourceHash},
        {"metadataOnlyApproval", IsReviewApprovalMetadataOnly(review.status)},
    };
}

[[nodiscard]] Json DangerousOperationCheckToJson(const DangerousOperationCheck& check)
{
    return Json{
        {"operationId", check.operationId},
        {"actorId", check.actorId},
        {"role", ToString(check.role)},
        {"operation", ToString(check.operation)},
        {"resourceId", check.resourceId},
        {"status", ToString(check.status)},
        {"reason", check.reason},
    };
}

} // namespace

PersistentArtifactLock MakePersistentLock(
    SagaShared::Collaboration::ResourceLock lock,
    CollaborationTarget target,
    std::uint64_t sequence)
{
    if (lock.resourceId.empty())
    {
        lock.resourceId = MakeTargetResourceId(target);
    }

    PersistentArtifactLock record;
    record.lock = std::move(lock);
    record.target = std::move(target);
    record.sequence = sequence;
    record.status = PersistentLockStatus::Active;
    return record;
}

PersistentLockStatus ClassifyPersistentLock(
    const PersistentArtifactLock& lock,
    std::uint64_t nowUnixMs) noexcept
{
    if (lock.status == PersistentLockStatus::Released ||
        lock.status == PersistentLockStatus::Conflict)
    {
        return lock.status;
    }
    if (lock.lock.expiresAtUnixMs != 0 && lock.lock.expiresAtUnixMs <= nowUnixMs)
    {
        return PersistentLockStatus::Stale;
    }
    return PersistentLockStatus::Active;
}

std::string SerializePersistentLocksReportJson(
    const std::vector<PersistentArtifactLock>& locks)
{
    Json entries = Json::array();
    for (const PersistentArtifactLock& lock : locks)
    {
        entries.push_back(PersistentLockToJson(lock));
    }

    const Json report{
        {"schemaVersion", 1},
        {"tool", "SagaCollaboration"},
        {"command", "persistent-locks"},
        {"status", "Passed"},
        {"locks", entries},
        {"diagnostics", Json::array()},
    };
    return report.dump(2) + "\n";
}

ArtifactComment MakeArtifactComment(
    std::string commentId,
    std::string threadId,
    std::string authorActorId,
    CollaborationTarget target,
    std::string body,
    std::uint64_t sequence)
{
    ArtifactComment comment;
    comment.commentId = std::move(commentId);
    comment.threadId = std::move(threadId);
    comment.authorActorId = std::move(authorActorId);
    comment.target = std::move(target);
    comment.body = std::move(body);
    comment.sequence = sequence;
    comment.status = ArtifactCommentStatus::Open;
    return comment;
}

void ResolveComment(ArtifactComment& comment) noexcept
{
    comment.status = ArtifactCommentStatus::Resolved;
}

void ReopenComment(ArtifactComment& comment) noexcept
{
    comment.status = ArtifactCommentStatus::Reopened;
}

std::string SerializeCommentsReportJson(const std::vector<ArtifactComment>& comments)
{
    Json entries = Json::array();
    for (const ArtifactComment& comment : comments)
    {
        entries.push_back(CommentToJson(comment));
    }

    const Json report{
        {"schemaVersion", 1},
        {"tool", "SagaCollaboration"},
        {"command", "artifact-comments"},
        {"status", "Passed"},
        {"comments", entries},
        {"diagnostics", Json::array()},
    };
    return report.dump(2) + "\n";
}

ReviewRequest MakeReviewRequest(
    std::string reviewId,
    std::string requesterActorId,
    std::vector<std::string> requestedReviewerActorIds,
    CollaborationTarget target,
    std::uint64_t sequence)
{
    ReviewRequest review;
    review.reviewId = std::move(reviewId);
    review.requesterActorId = std::move(requesterActorId);
    review.requestedReviewerActorIds = std::move(requestedReviewerActorIds);
    review.target = std::move(target);
    review.sequence = sequence;
    review.status = ReviewRequestStatus::Requested;
    return review;
}

void TransitionReviewRequest(ReviewRequest& review, ReviewRequestStatus status) noexcept
{
    review.status = status;
}

void RefreshReviewFreshness(ReviewRequest& review) noexcept
{
    if (!review.expectedSourceHash.empty() &&
        review.expectedSourceHash != review.actualSourceHash)
    {
        review.status = ReviewRequestStatus::Stale;
    }
    if (review.target.kind == CollaborationTargetKind::Unsupported)
    {
        review.status = ReviewRequestStatus::Blocked;
    }
}

std::string SerializeReviewReportJson(const std::vector<ReviewRequest>& reviews)
{
    Json entries = Json::array();
    for (const ReviewRequest& review : reviews)
    {
        entries.push_back(ReviewToJson(review));
    }

    const Json report{
        {"schemaVersion", 1},
        {"tool", "SagaCollaboration"},
        {"command", "review-requests"},
        {"status", "Passed"},
        {"reviews", entries},
        {"diagnostics", Json::array()},
    };
    return report.dump(2) + "\n";
}

DangerousOperationCheck CheckDangerousOperation(
    std::string operationId,
    const std::string& actorId,
    const std::vector<RoleAssignment>& roles,
    DangerousOperationKind operation,
    std::string resourceId)
{
    DangerousOperationCheck check;
    check.operationId = std::move(operationId);
    check.actorId = actorId;
    check.operation = operation;
    check.resourceId = std::move(resourceId);

    const auto roleIt = std::find_if(roles.begin(), roles.end(),
        [&actorId](const RoleAssignment& role)
        {
            return role.actorId == actorId;
        });
    if (roleIt == roles.end())
    {
        check.status = DangerousOperationCheckStatus::UnknownActor;
        check.reason = "actor has no local role metadata";
        return check;
    }

    check.role = roleIt->role;
    if (operation == DangerousOperationKind::Unknown)
    {
        check.status = DangerousOperationCheckStatus::UnknownOperation;
        check.reason = "operation is not in the local dangerous-operation list";
        return check;
    }

    const bool allowed = check.role == TeamRole::Owner ||
        (check.role == TeamRole::Programmer &&
            operation != DangerousOperationKind::ApprovePublishGate &&
            operation != DangerousOperationKind::OverrideLock) ||
        (check.role == TeamRole::QA &&
            operation == DangerousOperationKind::ApprovePublishGate);

    check.status = allowed
        ? DangerousOperationCheckStatus::AllowedByLocalMetadata
        : DangerousOperationCheckStatus::BlockedByLocalMetadata;
    check.reason = allowed
        ? "allowed by local role metadata"
        : "blocked by local role metadata";
    return check;
}

std::string SerializeRoleCheckReportJson(
    const std::vector<DangerousOperationCheck>& checks)
{
    Json entries = Json::array();
    for (const DangerousOperationCheck& check : checks)
    {
        entries.push_back(DangerousOperationCheckToJson(check));
    }

    const Json report{
        {"schemaVersion", 1},
        {"tool", "SagaCollaboration"},
        {"command", "role-check"},
        {"status", "Passed"},
        {"checks", entries},
        {"diagnostics", Json::array()},
    };
    return report.dump(2) + "\n";
}

std::string SerializeTransactionJsonLine(const SemanticTransaction& transaction)
{
    return TransactionToJson(transaction).dump();
}

bool WriteTransactionLog(const std::filesystem::path& path,
                         const std::vector<SemanticTransaction>& transactions,
                         std::string* diagnostic)
{
    std::string content;
    for (const SemanticTransaction& transaction : transactions)
    {
        content += SerializeTransactionJsonLine(transaction);
        content += '\n';
    }
    return WriteTextFile(path, content, diagnostic);
}

std::string SerializeConflictReportJson(const std::vector<CollaborationConflict>& conflicts)
{
    Json entries = Json::array();
    for (const CollaborationConflict& conflict : conflicts)
    {
        entries.push_back(ConflictToJson(conflict));
    }

    const Json report{
        {"schemaVersion", 0},
        {"conflicts", entries},
    };
    return report.dump(2) + "\n";
}

bool WriteConflictReport(const std::filesystem::path& path,
                         const std::vector<CollaborationConflict>& conflicts,
                         std::string* diagnostic)
{
    return WriteTextFile(path, SerializeConflictReportJson(conflicts), diagnostic);
}

std::string SerializeTeamRoomDashboardJson(const TeamRoomDashboardView& dashboard)
{
    Json actors = Json::array();
    for (const CollaborationActor& actor : dashboard.actors)
    {
        actors.push_back(ActorToJson(actor));
    }

    Json presence = Json::array();
    for (const ArtifactPresence& item : dashboard.presence)
    {
        presence.push_back(PresenceToJson(item));
    }

    Json locks = Json::array();
    for (const SagaShared::Collaboration::ResourceLock& lock : dashboard.locks)
    {
        locks.push_back(LockToJson(lock));
    }

    Json transactions = Json::array();
    for (const SemanticTransaction& transaction : dashboard.recentTransactions)
    {
        transactions.push_back(TransactionToJson(transaction));
    }

    Json conflicts = Json::array();
    for (const CollaborationConflict& conflict : dashboard.conflicts)
    {
        conflicts.push_back(ConflictToJson(conflict));
    }

    Json diagnostics = Json::array();
    for (const CollaborationArtifactRecord& artifact : dashboard.diagnosticsReviewStatus)
    {
        diagnostics.push_back(ArtifactToJson(artifact));
    }

    Json comments = Json::array();
    for (const ArtifactComment& comment : dashboard.comments)
    {
        comments.push_back(CommentToJson(comment));
    }

    Json reviews = Json::array();
    for (const ReviewRequest& review : dashboard.reviewQueue)
    {
        reviews.push_back(ReviewToJson(review));
    }

    Json dangerousChecks = Json::array();
    for (const DangerousOperationCheck& check : dashboard.dangerousOperationChecks)
    {
        dangerousChecks.push_back(DangerousOperationCheckToJson(check));
    }

    const Json report{
        {"schemaVersion", 1},
        {"tool", "SagaCollaboration"},
        {"command", "team-room-status"},
        {"status", "Passed"},
        {"actors", actors},
        {"presence", presence},
        {"locks", locks},
        {"recentTransactions", transactions},
        {"conflicts", conflicts},
        {"diagnosticsReviewStatus", diagnostics},
        {"comments", comments},
        {"reviewQueue", reviews},
        {"dangerousOperationChecks", dangerousChecks},
        {"packageStatusPlaceholder", dashboard.packageStatusPlaceholder},
        {"publishStatusPlaceholder", dashboard.publishStatusPlaceholder},
        {"diagnostics", Json::array()},
    };
    return report.dump(2) + "\n";
}

} // namespace SagaCollaboration
