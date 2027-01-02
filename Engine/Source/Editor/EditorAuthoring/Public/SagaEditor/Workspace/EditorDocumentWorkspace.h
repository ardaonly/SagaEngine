// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/Documents/SourceDocuments.h"
#include "SagaEditor/Project/ProjectManager.h"
#include "SagaEditor/Project/ProjectMutation.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaRuntime/Play/RuntimePlayContracts.hpp"

#include <memory>
#include <atomic>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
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
    /// Read the project's current intent. Package resolution still verifies the lock before Play.
    [[nodiscard]] bool FoldlightEnabled() const noexcept { return projectSource_ && foldlightEnabled_; }
    /// The scene the editor shows and Play starts: the project's first
    /// scene until another is picked.
    [[nodiscard]] SceneDocument* ActiveScene() const noexcept;
    [[nodiscard]] const std::vector<std::unique_ptr<SceneDocument>>& Scenes() const noexcept;
    /// Shows the scene with this id. False when the project has no such scene.
    [[nodiscard]] bool SetActiveScene(std::string_view sceneId);
    /// Adds a scene named `name` to the project and shows it. The file goes
    /// next to the first scene (Scenes/ when there is none) with a camera and
    /// a sun, and the project file lists it and is saved at once, so Play and
    /// Export see it. `scene` is null and `problem` says why when no project
    /// is open, the name has no letters or digits, the scene exists already,
    /// or the project file has unsaved edits.
    struct SceneCreation
    {
        SceneDocument* scene = nullptr;
        std::string problem;
    };
    [[nodiscard]] SceneCreation CreateScene(const std::string& name, SceneDimension dimension);
    /// A project model id must also be a single portable folder name.
    [[nodiscard]] static bool IsStaticModelId(std::string_view id);
    [[nodiscard]] static bool IsImportedModelId(std::string_view id);
    /// Decoded RGBA, vertices and animations can exceed the size of the original file.
    static constexpr std::size_t kMaxImportedModelBytes = 48U * 1024U * 1024U;
    /// The project still owns the converted mesh and material for this local import.
    [[nodiscard]] bool HasImportedModel(const std::string& id) const;
    /// Register a self-contained static model once, before placing instances.
    /// Returns an empty string on success. Never replace existing content.
    [[nodiscard]] std::string RegisterStaticModel(const std::string& id, const std::string& bytes);
    /// Register a part's models together. Matching sources are reused, never overwritten.
    /// The optional placement runs synchronously. A returned error rolls back
    /// only new registrations. User undo after successful placement keeps them.
    [[nodiscard]] std::string RegisterStaticModels(const std::map<std::string, std::string_view>& sources,
                                                   const std::function<std::string()>& place = {});
    struct Drawing
    {
        std::string source;
        bool copyOnly = false;
    };
    /// Only a drawing owned by this project can be edited. A drawing on
    /// an object can be opened as a copy without changing the object.
    [[nodiscard]] std::optional<Drawing> OpenDrawing(const std::string& id) const;
    /// Empty previous source means a new model. Never overwrite another edit.
    [[nodiscard]] std::string SaveDrawing(const std::string& id, const std::string& previous,
                                          const std::string& source);
    /// Takes a model that RegisterStaticModel kept out of the project again:
    /// its entry in the project file and its Content/Models/<id> folder.
    /// Refused while any scene still shows it. Empty on success.
    [[nodiscard]] std::string UnregisterStaticModel(const std::string& id);
    /// The scene an exported game starts in: the first one the project file
    /// lists, first in Scenes() too.
    [[nodiscard]] SceneDocument* StartScene() const noexcept;
    /// Moves this scene to the top of the project's scene list and saves the
    /// project file. Empty when done, otherwise why not.
    [[nodiscard]] std::string SetStartScene(std::string_view sceneId);
    /// The screen the project's game is made for, from the "screen" object of
    /// its project file: the defaults when it has none. Nullopt with
    /// `problem` set when the object is there but can't be used.
    [[nodiscard]] static std::optional<SagaRuntime::Play::GameScreenSettings> ReadScreenSettings(
        std::string_view projectText, std::string* problem = nullptr);
    /// The open project's screen, read from the project file as it stands.
    [[nodiscard]] std::optional<SagaRuntime::Play::GameScreenSettings> ScreenSettings(
        std::string* problem = nullptr) const;
    /// Writes the screen into the project file and saves it. A project that
    /// had no screen and keeps the defaults is left as it is. Empty when
    /// done, otherwise why not.
    [[nodiscard]] std::string SetScreenSettings(const SagaRuntime::Play::GameScreenSettings& screen);
    [[nodiscard]] const std::vector<std::unique_ptr<CSharpSourceDocument>>& Scripts() const noexcept;
    [[nodiscard]] const std::vector<std::unique_ptr<InputMapDocument>>& InputMaps() const noexcept;
    /// The project's controls file, made when the project has none: an empty
    /// Input/Input.saga.json that the project file lists, saved at once like
    /// a new scene. Null with `problem` set when no project is open, the
    /// project file has unsaved edits or the file can't be written.
    [[nodiscard]] InputMapDocument* EnsureInputMap(std::string* problem = nullptr);
    /// The C# file `fileName` in the project's script folder: its open
    /// document when the file exists, otherwise a new file written with
    /// `text` and opened. Null when no project is open, it has no script
    /// folder, or the file cannot be written.
    [[nodiscard]] CSharpSourceDocument* CreateOrOpenScript(
        const std::string& fileName, const std::string& text);
    /// Takes a C# file out of the project: the file moves to
    /// .saga/user/deleted-scripts under the project, where it can be fetched
    /// back by hand, and leaves Scripts(). The document itself stays alive
    /// until the project closes, so a panel still pointing at it is safe.
    /// Objects that run it are not changed here. Empty when done, otherwise
    /// why not.
    [[nodiscard]] std::string DeleteScript(const CSharpSourceDocument& script);
    [[nodiscard]] const std::vector<ProjectSourceEntry>& SourceListing() const noexcept;
    /// Why the last OpenProject call failed; empty after a successful open.
    [[nodiscard]] const std::vector<DocumentDiagnostic>& LastOpenDiagnostics() const noexcept;
    /// Stop on the first unsaved document without collecting or sorting its peers.
    [[nodiscard]] bool HasDirtyDocuments() const;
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
    /// Flush deferred journal writes without saving the project or changing undo history.
    /// False signals a recovery I/O problem. Pending writes can be retried.
    [[nodiscard]] bool FlushRecoveryCopies();
    /// Discard only candidates offered after a restart.
    bool DiscardRecoveryCopies();
    /// "Don't save" applies only to edits from the current session.
    [[nodiscard]] bool DiscardDirtyRecoveryCopies();
    /// After a failed switch, the old workspace still owns the unsaved edits.
    void RestoreDiscardedRecoveryCopies();
    [[nodiscard]] std::uint64_t Generation() const noexcept;
    [[nodiscard]] std::shared_ptr<const std::atomic_uint64_t> RevisionFence() const noexcept;
    [[nodiscard]] ChangeSubscription SubscribeChanges(ChangeCallback callback);
    void UnsubscribeChanges(ChangeSubscription subscription);

private:
    [[nodiscard]] std::string ReadRegisteredModel(const std::string& id, std::size_t limit) const;
    [[nodiscard]] bool OpenValidated(std::unique_ptr<ProjectManager> manager);
    void MarkChanged();

    std::shared_ptr<IProjectToolClient> client_;
    std::unique_ptr<ProjectManager> manager_;
    std::unique_ptr<ProjectDocument> projectSource_;
    bool foldlightEnabled_ = false;
    std::vector<std::unique_ptr<SceneDocument>> scenes_;
    std::size_t activeScene_ = 0;
    std::vector<std::unique_ptr<CSharpSourceDocument>> scripts_;
    /// Scripts taken out of the project, kept until it closes.
    std::vector<std::unique_ptr<CSharpSourceDocument>> deletedScripts_;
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
