// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/Documents/SourceDocuments.h"
#include "SagaEditor/Project/ProjectManager.h"
#include "SagaEditor/Project/ProjectMutation.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"

#include <memory>
#include <atomic>
#include <functional>
#include <map>
#include <vector>

namespace SagaEditor
{

enum class ProjectSourceClassification : std::uint8_t
{
    SourceTruth,
    GeneratedStateTrackedException,
    GeneratedState,
    PersonalState,
    SharedWorkspaceState,
};

struct ProjectSourceEntry
{
    std::string id;
    std::string kind;
    std::filesystem::path relativePath;
    ProjectSourceClassification classification = ProjectSourceClassification::SourceTruth;
};

class EditorDocumentWorkspace
{
public:
    using ChangeSubscription = std::uint64_t;
    using ChangeCallback = std::function<void()>;
    static constexpr ChangeSubscription InvalidChangeSubscription = 0;
    explicit EditorDocumentWorkspace(std::shared_ptr<IProjectToolClient> client = {});
    ~EditorDocumentWorkspace();

    [[nodiscard]] bool OpenProject(const std::filesystem::path& path);
    [[nodiscard]] ProjectToolResult CreateStarterArena(
        const ProjectTemplateRequest& request);
    [[nodiscard]] ProjectToolResult CreateProject(
        const ProjectTemplateRequest& request);
    void Close();

    [[nodiscard]] bool IsOpen() const noexcept;
    [[nodiscard]] const ProjectInfo* Project() const noexcept;
    [[nodiscard]] ProjectDocument* ProjectSource() const noexcept;
    [[nodiscard]] SceneDocument* ActiveScene() const noexcept;
    [[nodiscard]] const std::vector<std::unique_ptr<SceneDocument>>& Scenes() const noexcept;
    [[nodiscard]] const std::vector<std::unique_ptr<CSharpSourceDocument>>& Scripts() const noexcept;
    [[nodiscard]] const std::vector<std::unique_ptr<InputMapDocument>>& InputMaps() const noexcept;
    /// The C# file `fileName` in the project's script folder: its open
    /// document when the file exists, otherwise a new file written with
    /// `text` and opened. Null when no project is open, it has no script
    /// folder, or the file cannot be written.
    [[nodiscard]] CSharpSourceDocument* CreateOrOpenScript(
        const std::string& fileName, const std::string& text);
    [[nodiscard]] const std::vector<ProjectSourceEntry>& SourceListing() const noexcept;
    /// Why the last OpenProject call failed; empty after a successful open.
    [[nodiscard]] const std::vector<DocumentDiagnostic>& LastOpenDiagnostics() const noexcept;
    [[nodiscard]] std::vector<std::string> DirtyDocumentIds() const;
    [[nodiscard]] bool HasRecoveryRequired() const noexcept;
    [[nodiscard]] const std::vector<ProjectMutationRecoveryResult>&
        PackageRecovery() const noexcept;
    [[nodiscard]] bool SaveAll();
    /// Documents with unsaved edits left behind by a session that ended
    /// without saving (a crash). Every edit writes a recovery copy under
    /// .saga/user/recovery; saving removes it.
    [[nodiscard]] std::vector<std::string> RecoverableDocumentIds() const;
    /// Brings those edits back as unsaved changes. False if any failed.
    [[nodiscard]] bool RecoverUnsavedChanges();
    /// Deletes every recovery copy, for "Discard" after a crash or
    /// "Don't save" on close. Unsaved edits still in memory stay.
    void DiscardRecoveryCopies();
    [[nodiscard]] std::uint64_t Generation() const noexcept;
    [[nodiscard]] std::shared_ptr<const std::atomic_uint64_t> RevisionFence() const noexcept;
    [[nodiscard]] ChangeSubscription SubscribeChanges(ChangeCallback callback);
    void UnsubscribeChanges(ChangeSubscription subscription);

private:
    [[nodiscard]] bool OpenValidated(std::unique_ptr<ProjectManager> manager);
    void MarkChanged();

    std::shared_ptr<IProjectToolClient> client_;
    std::unique_ptr<ProjectManager> manager_;
    std::unique_ptr<ProjectDocument> projectSource_;
    std::vector<std::unique_ptr<SceneDocument>> scenes_;
    std::vector<std::unique_ptr<CSharpSourceDocument>> scripts_;
    std::vector<std::unique_ptr<InputMapDocument>> inputs_;
    std::vector<ProjectSourceEntry> listing_;
    std::vector<ProjectMutationRecoveryResult> packageRecovery_;
    std::vector<DocumentDiagnostic> openDiagnostics_;
    std::map<ChangeSubscription, ChangeCallback> callbacks_;
    ChangeSubscription nextSubscription_ = 1;
    std::shared_ptr<std::atomic_uint64_t> revisionFence_ =
        std::make_shared<std::atomic_uint64_t>(1);
};

} // namespace SagaEditor
