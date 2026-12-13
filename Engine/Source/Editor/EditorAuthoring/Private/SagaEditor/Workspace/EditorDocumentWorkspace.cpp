// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include "SagaEngine/Core/Platform/ErrorText.h"

#include <algorithm>
#include <fstream>

namespace SagaEditor
{
EditorDocumentWorkspace::EditorDocumentWorkspace(std::shared_ptr<IProjectToolClient> client)
    : client_(std::move(client)) {}
EditorDocumentWorkspace::~EditorDocumentWorkspace()
{
    revisionFence_->fetch_add(1, std::memory_order_release);
}

bool EditorDocumentWorkspace::OpenProject(const std::filesystem::path& path)
{
    openDiagnostics_.clear();
    auto next = std::make_unique<ProjectManager>(client_);
    if (!next->OpenProject(path.string()))
    {
        openDiagnostics_ = next->LastDiagnostics();
        return false;
    }
    return OpenValidated(std::move(next));
}

ProjectToolResult EditorDocumentWorkspace::CreateStarterArena(
    const ProjectTemplateRequest& request)
{
    return CreateProject(request);
}

ProjectToolResult EditorDocumentWorkspace::CreateProject(
    const ProjectTemplateRequest& request)
{
    openDiagnostics_.clear();
    auto next = std::make_unique<ProjectManager>(client_);
    auto result = next->CreateProject(request);
    if (!result.passed) return result;
    if (!OpenValidated(std::move(next)))
    {
        result.passed = false;
        result.diagnostics.push_back({
            "Project.Workspace.OpenFailed",
            "The project was created, but its canonical documents could not be opened.",
            result.project.manifestPath});
        result.diagnostics.insert(result.diagnostics.end(),
            openDiagnostics_.begin(), openDiagnostics_.end());
    }
    return result;
}

bool EditorDocumentWorkspace::OpenValidated(std::unique_ptr<ProjectManager> nextManager)
{
    const auto& project = nextManager->GetCurrentProject();
    auto nextRecovery = ProjectMutationRecovery::Scan(project.rootPath);
    const auto loadFailed = [this](const auto& document, const std::filesystem::path& path)
    {
        openDiagnostics_ = document.Diagnostics();
        if (openDiagnostics_.empty())
            openDiagnostics_.push_back({"Project.Open.DocumentLoadFailed",
                "A project document could not be loaded.", path});
        return false;
    };
    auto nextProject = std::make_unique<ProjectDocument>(project.manifestPath);
    if (!nextProject->Load()) return loadFailed(*nextProject, project.manifestPath);
    std::vector<std::unique_ptr<SceneDocument>> nextScenes;
    std::vector<std::unique_ptr<CSharpSourceDocument>> nextScripts;
    std::vector<std::unique_ptr<InputMapDocument>> nextInputs;
    std::vector<ProjectSourceEntry> nextListing{{"project", "project",
        std::filesystem::path(project.manifestPath).filename(),
        ProjectSourceClassification::SourceTruth}};

    for (const auto& source : project.sources)
    {
        nextListing.push_back({source.id, source.kind, source.relativePath,
            ProjectSourceClassification::SourceTruth});
        if (source.category == "scene")
        {
            auto document = std::make_unique<SceneDocument>(source.absolutePath);
            if (!document->Load()) return loadFailed(*document, source.absolutePath);
            nextScenes.push_back(std::move(document));
        }
        else if (source.category == "inputMap")
        {
            auto document = std::make_unique<InputMapDocument>(source.absolutePath);
            if (!document->Load()) return loadFailed(*document, source.absolutePath);
            nextInputs.push_back(std::move(document));
        }
        else if (source.category == "scriptFolder")
        {
            std::error_code error;
            std::vector<std::filesystem::path> paths;
            for (const auto& entry : std::filesystem::recursive_directory_iterator(source.absolutePath, error))
                if (entry.is_regular_file() && entry.path().extension() == ".cs") paths.push_back(entry.path());
            if (error)
            {
                openDiagnostics_ = {{"Project.Open.ScriptFolderUnreadable",
                    "The script folder could not be read: " + SagaEngine::Core::ErrorText(error),
                    source.absolutePath}};
                return false;
            }
            std::sort(paths.begin(), paths.end());
            for (const auto& path : paths)
            {
                auto document = std::make_unique<CSharpSourceDocument>(path);
                if (!document->Load()) return loadFailed(*document, path);
                nextListing.push_back({"script:" + path.filename().string(), "csharp-source",
                    std::filesystem::relative(path, project.rootPath), ProjectSourceClassification::SourceTruth});
                nextScripts.push_back(std::move(document));
            }
        }
    }
    const auto lock = std::filesystem::path(project.rootPath) / "SagaPackage.lock";
    if (std::filesystem::is_regular_file(lock))
        nextListing.push_back({"package-lock", "package-lock", "SagaPackage.lock",
            ProjectSourceClassification::GeneratedStateTrackedException});
    std::sort(nextListing.begin(), nextListing.end(), [](const auto& left, const auto& right)
    {
        return left.relativePath.generic_string() < right.relativePath.generic_string();
    });
    manager_ = std::move(nextManager);
    projectSource_ = std::move(nextProject);
    scenes_ = std::move(nextScenes);
    scripts_ = std::move(nextScripts);
    inputs_ = std::move(nextInputs);
    listing_ = std::move(nextListing);
    packageRecovery_ = std::move(nextRecovery);
    (void)projectSource_->SubscribeChanges([this] { MarkChanged(); });
    for (const auto& scene : scenes_)
        (void)scene->SubscribeChanges([this] { MarkChanged(); });
    for (const auto& script : scripts_)
        (void)script->SubscribeChanges([this] { MarkChanged(); });
    for (const auto& input : inputs_)
        (void)input->SubscribeChanges([this] { MarkChanged(); });
    MarkChanged();
    return true;
}

void EditorDocumentWorkspace::Close()
{
    if (manager_) manager_->CloseProject();
    manager_.reset();
    projectSource_.reset();
    scenes_.clear(); scripts_.clear(); inputs_.clear(); listing_.clear();
    packageRecovery_.clear();
    MarkChanged();
}

void EditorDocumentWorkspace::MarkChanged()
{
    revisionFence_->fetch_add(1, std::memory_order_release);
    const auto callbacks = callbacks_;
    for (const auto& [subscription, callback] : callbacks)
    { (void)subscription; if (callback) callback(); }
}

bool EditorDocumentWorkspace::IsOpen() const noexcept { return manager_ && manager_->IsProjectOpen(); }
const ProjectInfo* EditorDocumentWorkspace::Project() const noexcept
{ return IsOpen() ? &manager_->GetCurrentProject() : nullptr; }
ProjectDocument* EditorDocumentWorkspace::ProjectSource() const noexcept { return projectSource_.get(); }
SceneDocument* EditorDocumentWorkspace::ActiveScene() const noexcept
{ return scenes_.empty() ? nullptr : scenes_.front().get(); }
const std::vector<std::unique_ptr<SceneDocument>>& EditorDocumentWorkspace::Scenes() const noexcept { return scenes_; }
const std::vector<std::unique_ptr<CSharpSourceDocument>>& EditorDocumentWorkspace::Scripts() const noexcept { return scripts_; }
const std::vector<std::unique_ptr<InputMapDocument>>& EditorDocumentWorkspace::InputMaps() const noexcept { return inputs_; }
const std::vector<ProjectSourceEntry>& EditorDocumentWorkspace::SourceListing() const noexcept { return listing_; }
const std::vector<DocumentDiagnostic>& EditorDocumentWorkspace::LastOpenDiagnostics() const noexcept
{ return openDiagnostics_; }

CSharpSourceDocument* EditorDocumentWorkspace::CreateOrOpenScript(
    const std::string& fileName, const std::string& text)
{
    if (!IsOpen() || fileName.empty() || std::filesystem::path(fileName).has_parent_path()) return nullptr;
    const auto& project = manager_->GetCurrentProject();
    const auto folder = std::find_if(project.sources.begin(), project.sources.end(),
        [](const auto& source) { return source.category == "scriptFolder"; });
    if (folder == project.sources.end()) return nullptr;
    const auto path = std::filesystem::path(folder->absolutePath) / fileName;
    std::error_code error;
    for (const auto& script : scripts_)
        if (std::filesystem::equivalent(script->Snapshot().canonicalSourcePath, path, error))
            return script.get();
    if (std::filesystem::exists(path, error)) return nullptr; // Not a script this workspace loaded.
    std::filesystem::create_directories(path.parent_path(), error);
    {
        std::ofstream stream(path, std::ios::binary);
        stream << text;
        if (!stream) return nullptr;
    }
    auto document = std::make_unique<CSharpSourceDocument>(path);
    if (!document->Load()) return nullptr;
    (void)document->SubscribeChanges([this] { MarkChanged(); });
    auto* created = document.get();
    const auto position = std::upper_bound(scripts_.begin(), scripts_.end(), path,
        [](const auto& candidate, const auto& script)
        { return candidate < script->Snapshot().canonicalSourcePath; });
    scripts_.insert(position, std::move(document));
    listing_.push_back({"script:" + path.filename().string(), "csharp-source",
        std::filesystem::relative(path, project.rootPath), ProjectSourceClassification::SourceTruth});
    std::sort(listing_.begin(), listing_.end(), [](const auto& left, const auto& right)
    {
        return left.relativePath.generic_string() < right.relativePath.generic_string();
    });
    MarkChanged();
    return created;
}

std::vector<std::string> EditorDocumentWorkspace::DirtyDocumentIds() const
{
    std::vector<std::string> ids;
    if (projectSource_ && projectSource_->Snapshot().dirty)
        ids.push_back(projectSource_->Snapshot().documentId);
    const auto append = [&ids](const auto& documents)
    {
        for (const auto& document : documents)
            if (document->Snapshot().dirty) ids.push_back(document->Snapshot().documentId);
    };
    append(scenes_); append(scripts_); append(inputs_);
    std::sort(ids.begin(), ids.end());
    return ids;
}

bool EditorDocumentWorkspace::HasRecoveryRequired() const noexcept
{
    return std::any_of(packageRecovery_.begin(), packageRecovery_.end(),
        [](const auto& result)
        {
            return result.action == ProjectMutationRecoveryAction::RecoveryRequired ||
                result.action == ProjectMutationRecoveryAction::UnsupportedJournal;
        });
}

const std::vector<ProjectMutationRecoveryResult>&
EditorDocumentWorkspace::PackageRecovery() const noexcept
{ return packageRecovery_; }

bool EditorDocumentWorkspace::SaveAll()
{
    const auto save = [](const auto& documents)
    {
        for (const auto& document : documents)
        {
            if (!document->Snapshot().dirty) continue;
            if (document->Save() != DocumentSaveStatus::Saved) return false;
        }
        return true;
    };
    if (projectSource_ && projectSource_->Snapshot().dirty &&
        projectSource_->Save() != DocumentSaveStatus::Saved) return false;
    return save(scenes_) && save(scripts_) && save(inputs_);
}

namespace
{
template <typename Visit>
void ForEachDocument(ProjectDocument* project,
                     const std::vector<std::unique_ptr<SceneDocument>>& scenes,
                     const std::vector<std::unique_ptr<CSharpSourceDocument>>& scripts,
                     const std::vector<std::unique_ptr<InputMapDocument>>& inputs,
                     Visit&& visit)
{
    if (project) visit(*project);
    for (const auto& document : scenes) visit(*document);
    for (const auto& document : scripts) visit(*document);
    for (const auto& document : inputs) visit(*document);
}

// A recovery copy next to a document that has no unsaved edits in memory was
// written by an earlier session that never saved. (While editing, the current
// session keeps its own copy up to date; that one is not "left behind".)
template <typename Document>
bool LeftBehind(const Document& document)
{
    return !document.Snapshot().dirty &&
        document.Recovery().status == DocumentRecoveryStatus::Recoverable;
}
} // namespace

std::vector<std::string> EditorDocumentWorkspace::RecoverableDocumentIds() const
{
    std::vector<std::string> ids;
    ForEachDocument(projectSource_.get(), scenes_, scripts_, inputs_,
        [&ids](const auto& document)
        {
            if (LeftBehind(document))
                ids.push_back(document.Snapshot().documentId);
        });
    std::sort(ids.begin(), ids.end());
    return ids;
}

bool EditorDocumentWorkspace::RecoverUnsavedChanges()
{
    bool all = true;
    bool any = false;
    ForEachDocument(projectSource_.get(), scenes_, scripts_, inputs_,
        [&all, &any](auto& document)
        {
            if (!LeftBehind(document))
                return;
            any = true;
            all = document.RecoverAsDirtyBuffer() && all;
        });
    if (any) MarkChanged();
    return all;
}

void EditorDocumentWorkspace::DiscardRecoveryCopies()
{
    ForEachDocument(projectSource_.get(), scenes_, scripts_, inputs_,
        [](auto& document) { (void)document.DiscardRecovery(); });
}

std::uint64_t EditorDocumentWorkspace::Generation() const noexcept
{ return revisionFence_->load(std::memory_order_acquire); }

std::shared_ptr<const std::atomic_uint64_t>
EditorDocumentWorkspace::RevisionFence() const noexcept
{ return revisionFence_; }

EditorDocumentWorkspace::ChangeSubscription EditorDocumentWorkspace::SubscribeChanges(
    ChangeCallback callback)
{
    if (!callback) return InvalidChangeSubscription;
    const auto subscription = nextSubscription_++;
    callbacks_.emplace(subscription, std::move(callback));
    return subscription;
}

void EditorDocumentWorkspace::UnsubscribeChanges(ChangeSubscription subscription)
{
    callbacks_.erase(subscription);
}

} // namespace SagaEditor
