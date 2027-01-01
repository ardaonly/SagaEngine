// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditor/Kit/ModelFormat.h"

#include "SagaEngine/Core/Platform/ErrorText.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <set>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;

bool UsesFoldlight(std::string_view project)
{
    const auto source = Json::parse(project, nullptr, false);
    const auto dependencies = source.find("dependencies");
    if (dependencies == source.end() || !dependencies->is_array()) return false;
    for (const auto& item : *dependencies)
    {
        if (!item.is_object() || (item.contains("source") && !item["source"].is_null()) ||
            !item.contains("packageId") || item["packageId"] != "com.saga.foldlight" ||
            !item.contains("version") || !item["version"].is_string() ||
            item["version"].get_ref<const std::string&>() != SagaRuntime::Play::kContentContractVersion ||
            !item.contains("modules") || !item["modules"].is_array()) continue;
        for (const auto& module : item["modules"])
            if (module == "foldlight.scene") return true;
    }
    return false;
}

/// "Level 2" -> "level-2": lower case letters and digits joined by dashes.
std::string SceneSlug(const std::string& name)
{
    std::string slug;
    for (const unsigned char character : name)
    {
        if (std::isalnum(character)) slug.push_back(static_cast<char>(std::tolower(character)));
        else if (!slug.empty() && slug.back() != '-') slug.push_back('-');
    }
    while (!slug.empty() && slug.back() == '-') slug.pop_back();
    return slug;
}

/// "level 2" -> "Level2": the file name keeps the creator's letters.
std::string SceneFileStem(const std::string& name)
{
    std::string stem;
    bool upper = true;
    for (const unsigned char character : name)
    {
        if (!std::isalnum(character)) { upper = true; continue; }
        stem.push_back(static_cast<char>(upper ? std::toupper(character) : character));
        upper = false;
    }
    return stem;
}

Json Transform(Json position, Json rotation)
{
    return {{"type", "Transform"}, {"position", std::move(position)},
            {"rotation", std::move(rotation)}, {"scale", {1, 1, 1}}};
}

Json Entity(std::string id, std::string name, Json components)
{
    return {{"entityId", std::move(id)}, {"name", std::move(name)},
            {"components", std::move(components)}};
}

/// A 3D scene starts with ground, a sun and a camera looking at the middle;
/// a 2D scene with a flat camera in front of the X/Y plane and a sun facing it.
Json StarterScene(const std::string& sceneId, int schemaVersion, SceneDimension dimension)
{
    const Json sun = {{"type", "DirectionalLight"}, {"color", {1, 0.96, 0.88}},
                      {"intensity", 1.2}, {"castsShadows", true}};
    Json entities = Json::array();
    Json scene = {{"schemaVersion", schemaVersion}, {"sceneId", sceneId}};
    if (dimension == SceneDimension::TwoD)
    {
        scene["dimension"] = "2D";
        entities.push_back(Entity("sun", "Sun",
            {Transform({0, 0, 5}, {0, 0, 0, 1}), sun}));
        entities.push_back(Entity("main-camera", "MainCamera",
            {Transform({0, 0, 10}, {0, 0, 0, 1}),
             {{"type", "Camera"}, {"projection", "Orthographic"}, {"primary", true},
              {"orthographicSize", 5.0}, {"nearClip", 0.1}, {"farClip", 100}}}));
    }
    else
    {
        entities.push_back(Entity("ground", "Ground",
            {Transform({0, 0, 0}, {0, 0, 0, 1}),
             {{"type", "MeshRenderer"}, {"meshAssetId", "saga.primitive.plane.mesh"},
              {"materialAssetId", "saga.primitive.plane.material"}}}));
        entities.push_back(Entity("sun", "Sun",
            {Transform({0, 5, 0}, {-0.382683, 0.353553, 0.146447, 0.840896}), sun}));
        entities.push_back(Entity("main-camera", "MainCamera",
            {Transform({0, 4, 8}, {-0.173648, 0, 0, 0.984808}),
             {{"type", "Camera"}, {"projection", "Perspective"}, {"primary", true},
              {"verticalFovDegrees", 60}, {"nearClip", 0.1}, {"farClip", 200}}}));
    }
    // From schema 3 the scene says whether it is 2D or 3D, and every
    // object says what it is; a new scene's objects all live in the world.
    if (schemaVersion >= 3)
    {
        scene["dimension"] = dimension == SceneDimension::TwoD ? "2D" : "3D";
        for (auto& entity : entities)
        {
            const auto id = entity["entityId"].get<std::string>();
            entity["kind"] = id == "main-camera" ? "Camera" : id == "sun" ? "Light" : "Part";
            entity["place"] = "World";
        }
    }
    scene["entities"] = std::move(entities);
    return scene;
}
} // namespace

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
    // Viewports detach their old scene subscriptions in MarkChanged below.
    // Keep those scenes alive until the synchronous callbacks have returned.
    scenes_.swap(nextScenes);
    activeScene_ = 0;
    scripts_ = std::move(nextScripts);
    inputs_ = std::move(nextInputs);
    listing_ = std::move(nextListing);
    packageRecovery_ = std::move(nextRecovery);
    foldlightEnabled_ = UsesFoldlight(projectSource_->Text());
    (void)projectSource_->SubscribeChanges([this]
    {
        foldlightEnabled_ = UsesFoldlight(projectSource_->Text());
        MarkChanged();
    });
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
    decltype(scenes_) previousScenes;
    previousScenes.swap(scenes_); // As on project replacement, detach observers before destruction.
    scripts_.clear(); inputs_.clear(); listing_.clear();
    deletedScripts_.clear();
    activeScene_ = 0;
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
{ return activeScene_ < scenes_.size() ? scenes_[activeScene_].get() : nullptr; }

bool EditorDocumentWorkspace::SetActiveScene(std::string_view sceneId)
{
    for (std::size_t index = 0; index < scenes_.size(); ++index)
    {
        if (scenes_[index]->SceneId() != sceneId) continue;
        if (index != activeScene_)
        {
            activeScene_ = index;
            MarkChanged();
        }
        return true;
    }
    return false;
}

SceneDocument* EditorDocumentWorkspace::StartScene() const noexcept
{ return scenes_.empty() ? nullptr : scenes_.front().get(); }

std::string EditorDocumentWorkspace::SetStartScene(std::string_view sceneId)
{
    if (!IsOpen() || !projectSource_) return "Open a project first.";
    const auto found = std::find_if(scenes_.begin(), scenes_.end(),
        [sceneId](const auto& scene) { return scene->SceneId() == sceneId; });
    if (found == scenes_.end()) return "The project has no such scene.";
    if (found == scenes_.begin()) return {};
    if (projectSource_->Snapshot().dirty) return "Save the project before changing the start scene.";
    Json manifest = Json::parse(projectSource_->Text(), nullptr, false);
    if (!manifest.is_object() || !manifest.contains("scenes") || !manifest["scenes"].is_array())
        return "The project file could not be read.";
    auto& listed = manifest["scenes"];
    const auto entry = std::find_if(listed.begin(), listed.end(), [sceneId](const Json& item)
    { return item.is_object() && item.value("id", std::string{}) == sceneId; });
    if (entry == listed.end()) return "The project file does not list that scene.";
    Json moved = *entry;
    listed.erase(entry);
    listed.insert(listed.begin(), std::move(moved));
    const auto text = manifest.dump(2) + "\n";
    if (text != projectSource_->Text() && (!projectSource_->ReplaceText(text) ||
        projectSource_->Save() != DocumentSaveStatus::Saved))
    {
        if (projectSource_->Snapshot().dirty) (void)projectSource_->Reload();
        return "Couldn't save the project file.";
    }
    // Scenes() follows the project file; the open scene stays open.
    auto* active = ActiveScene();
    std::rotate(scenes_.begin(), found, found + 1);
    for (std::size_t index = 0; index < scenes_.size(); ++index)
        if (scenes_[index].get() == active) activeScene_ = index;
    MarkChanged();
    return {};
}

std::optional<SagaRuntime::Play::GameScreenSettings> EditorDocumentWorkspace::ReadScreenSettings(
    const std::string_view projectText, std::string* problem)
{
    std::string why;
    std::optional<SagaRuntime::Play::GameScreenSettings> screen;
    const Json manifest = Json::parse(projectText, nullptr, false);
    if (!manifest.is_object()) why = "The project file could not be read.";
    else if (const auto found = manifest.find("screen"); found == manifest.end())
        screen = SagaRuntime::Play::GameScreenSettings{};
    else
    {
        screen = SagaRuntime::Play::ParseGameScreenSettings(found->dump(), why);
        if (!screen) why = "The project's screen settings can't be used. " + why;
    }
    if (problem) *problem = screen ? std::string{} : why;
    return screen;
}

std::optional<SagaRuntime::Play::GameScreenSettings> EditorDocumentWorkspace::ScreenSettings(
    std::string* problem) const
{
    if (!IsOpen() || !projectSource_)
    {
        if (problem) *problem = "Open a project first.";
        return std::nullopt;
    }
    return ReadScreenSettings(projectSource_->Text(), problem);
}

std::string EditorDocumentWorkspace::SetScreenSettings(
    const SagaRuntime::Play::GameScreenSettings& screen)
{
    if (!IsOpen() || !projectSource_) return "Open a project first.";
    if (projectSource_->Snapshot().dirty) return "Save the project before changing its screen.";
    std::string problem;
    if (!SagaRuntime::Play::ParseGameScreenSettings(
            SagaRuntime::Play::GameScreenSettingsJson(screen), problem))
        return problem;
    Json manifest = Json::parse(projectSource_->Text(), nullptr, false);
    if (!manifest.is_object()) return "The project file could not be read.";
    if (!manifest.contains("screen") && screen == SagaRuntime::Play::GameScreenSettings{})
        return {};
    manifest["screen"] = Json::parse(SagaRuntime::Play::GameScreenSettingsJson(screen));
    const auto text = manifest.dump(2) + "\n";
    if (text == projectSource_->Text()) return {};
    if (!projectSource_->ReplaceText(text) ||
        projectSource_->Save() != DocumentSaveStatus::Saved)
    {
        if (projectSource_->Snapshot().dirty) (void)projectSource_->Reload();
        return "Couldn't save the project file.";
    }
    MarkChanged();
    return {};
}

EditorDocumentWorkspace::SceneCreation EditorDocumentWorkspace::CreateScene(
    const std::string& name, SceneDimension dimension)
{
    if (!IsOpen() || !projectSource_) return {nullptr, "Open a project first."};
    const auto slug = SceneSlug(name);
    const auto stem = SceneFileStem(name);
    if (slug.empty() || stem.empty())
        return {nullptr, "Give the scene a name with letters or numbers."};
    if (projectSource_->Snapshot().dirty)
        return {nullptr, "Save the project before adding a scene."};

    Json manifest = Json::parse(projectSource_->Text(), nullptr, false);
    if (!manifest.is_object()) return {nullptr, "The project file could not be read."};
    // Ids are unique across the whole project file, not only among scenes.
    std::set<std::string> taken;
    for (const auto& [key, value] : manifest.items())
    {
        (void)key;
        if (!value.is_array()) continue;
        for (const auto& item : value)
            if (item.is_object() && item.contains("id") && item["id"].is_string())
                taken.insert(item["id"].get<std::string>());
    }
    const auto& project = manager_->GetCurrentProject();
    const std::filesystem::path root = project.rootPath;
    const auto folder = scenes_.empty() ? std::filesystem::path("Scenes") :
        std::filesystem::relative(scenes_.front()->Snapshot().canonicalSourcePath, root).parent_path();
    const auto relativePath = folder / (stem + ".sagascene");
    const auto path = root / relativePath;
    std::error_code error;
    const auto sceneId = slug + ".scene";
    if (taken.contains(sceneId) || std::filesystem::exists(path, error))
        return {nullptr, "There is already a scene called " + stem + "."};

    // The new scene speaks the same scene version as the project's first one.
    const int schemaVersion = [this]
    {
        if (scenes_.empty()) return 1;
        std::error_code readError;
        const auto first = Json::parse(ReadDocumentBytes(
            scenes_.front()->Snapshot().canonicalSourcePath, readError), nullptr, false);
        if (readError || !first.is_object()) return 1;
        const auto version = first.value("schemaVersion", 1);
        return version == 3 ? 3 : version == 2 ? 2 : 1;
    }();
    std::filesystem::create_directories(path.parent_path(), error);
    {
        std::ofstream stream(path, std::ios::binary);
        stream << StarterScene(sceneId, schemaVersion, dimension).dump(2) << "\n";
        if (!stream)
            return {nullptr, "Couldn't write " + relativePath.generic_string() + "."};
    }
    auto& scenes = manifest["scenes"];
    if (!scenes.is_array()) scenes = Json::array();
    scenes.push_back({{"id", sceneId}, {"kind", "scene"}, {"path", relativePath.generic_string()}});
    auto document = std::make_unique<SceneDocument>(path);
    if (!projectSource_->ReplaceText(manifest.dump(2) + "\n") ||
        projectSource_->Save() != DocumentSaveStatus::Saved || !document->Load())
    {
        // Leave the project as it was: no file the project does not list.
        if (projectSource_->Snapshot().dirty) (void)projectSource_->Reload();
        std::filesystem::remove(path, error);
        return {nullptr, "Couldn't add the scene to the project file."};
    }
    (void)document->SubscribeChanges([this] { MarkChanged(); });
    auto* created = document.get();
    scenes_.push_back(std::move(document));
    activeScene_ = scenes_.size() - 1;
    listing_.push_back({sceneId, "scene", relativePath, ProjectSourceClassification::SourceTruth});
    std::sort(listing_.begin(), listing_.end(), [](const auto& left, const auto& right)
    {
        return left.relativePath.generic_string() < right.relativePath.generic_string();
    });
    MarkChanged();
    return {created, {}};
}

InputMapDocument* EditorDocumentWorkspace::EnsureInputMap(std::string* problem)
{
    const auto fail = [problem](std::string why) -> InputMapDocument*
    {
        if (problem) *problem = std::move(why);
        return nullptr;
    };
    if (!inputs_.empty()) return inputs_.front().get();
    if (!IsOpen() || !projectSource_) return fail("Open a project first.");
    if (projectSource_->Snapshot().dirty) return fail("Save the project before adding controls.");
    Json manifest = Json::parse(projectSource_->Text(), nullptr, false);
    if (!manifest.is_object() || (manifest.contains("inputMaps") && !manifest["inputMaps"].is_array()))
        return fail("The project file could not be read.");
    std::set<std::string> taken;
    for (const auto& [key, value] : manifest.items())
    {
        (void)key;
        if (!value.is_array()) continue;
        for (const auto& item : value)
            if (item.is_object() && item.contains("id") && item["id"].is_string())
                taken.insert(item["id"].get<std::string>());
    }
    std::string mapId = "controls.input";
    for (int number = 2; taken.contains(mapId); ++number)
        mapId = "controls-" + std::to_string(number) + ".input";
    const std::filesystem::path root = manager_->GetCurrentProject().rootPath;
    auto relativePath = std::filesystem::path("Input") / "Input.saga.json";
    std::error_code error;
    for (int number = 2; std::filesystem::exists(root / relativePath, error); ++number)
        relativePath = std::filesystem::path("Input") / ("Input" + std::to_string(number) + ".saga.json");
    const auto path = root / relativePath;
    std::filesystem::create_directories(path.parent_path(), error);
    {
        std::ofstream stream(path, std::ios::binary);
        stream << Json{{"actions", Json::array()}, {"inputMapId", mapId}, {"schemaVersion", 1}}.dump(2) << "\n";
        if (!stream) return fail("Couldn't write " + relativePath.generic_string() + ".");
    }
    auto& maps = manifest["inputMaps"];
    if (!maps.is_array()) maps = Json::array();
    maps.push_back({{"id", mapId}, {"kind", "input-map"}, {"path", relativePath.generic_string()}});
    auto document = std::make_unique<InputMapDocument>(path);
    if (!projectSource_->ReplaceText(manifest.dump(2) + "\n") ||
        projectSource_->Save() != DocumentSaveStatus::Saved || !document->Load())
    {
        if (projectSource_->Snapshot().dirty) (void)projectSource_->Reload();
        std::filesystem::remove(path, error);
        return fail("Couldn't add the controls file to the project file.");
    }
    (void)document->SubscribeChanges([this] { MarkChanged(); });
    auto* created = document.get();
    inputs_.push_back(std::move(document));
    listing_.push_back({mapId, "input-map", relativePath, ProjectSourceClassification::SourceTruth});
    std::sort(listing_.begin(), listing_.end(), [](const auto& left, const auto& right)
    {
        return left.relativePath.generic_string() < right.relativePath.generic_string();
    });
    MarkChanged();
    return created;
}

namespace
{
bool IsDrawingId(const std::string& id)
{
    return id.starts_with("drawing.") && id.size() > 8 && id.size() <= 56 &&
        id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_", 8) ==
            std::string::npos;
}

bool IsProfileModel(const std::string& id, const std::string& source, bool* studio = nullptr)
{
    const auto model = Json::parse(source, nullptr, false);
    if (!model.is_object() || !model.contains("geometry") || !model.contains("provenance")) return false;
    const auto& geometry = model.at("geometry");
    const auto& provenance = model.at("provenance");
    if (!provenance.contains("origin") || !provenance.at("origin").is_string() ||
        provenance.at("origin").get_ref<const std::string&>().empty()) return false;
    const auto& origin = provenance.at("origin").get_ref<const std::string&>();
    if (studio) *studio = IsDrawingId(id) &&
        (origin == "Saga Studio drawing" || origin.starts_with("Saga Studio drawing from "));
    return model.contains("schemaVersion") && model.at("schemaVersion") == 2 &&
           model.contains("kind") && model.at("kind") == "static-model" &&
           model.contains("assetId") && model.at("assetId") == id &&
           geometry.size() == 1 && ((geometry.contains("profile") && geometry.at("profile").is_object()) ||
                                    (geometry.contains("paint") && geometry.at("paint").is_object()) ||
                                    (geometry.contains("quadMesh") && geometry.at("quadMesh").is_object()));
}
} // namespace

std::string EditorDocumentWorkspace::ReadRegisteredModel(const std::string& id, std::size_t limit) const
{
    namespace fs = std::filesystem;
    if (!Project() || !projectSource_ || id.empty() || id.front() == '.' || id.back() == '.' ||
        id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") !=
            std::string::npos) return {};
    const auto relative = fs::path("Content") / "Models" / id / "model.asset.json";
    const auto manifest = Json::parse(projectSource_->Text(), nullptr, false);
    const Json reference = {{"id", id}, {"kind", "static-model"}, {"path", relative.generic_string()}};
    if (!manifest.is_object() || !manifest.contains("assets") || !manifest.at("assets").is_array() ||
        std::count(manifest.at("assets").begin(), manifest.at("assets").end(), reference) != 1) return {};

    std::error_code error;
    auto path = fs::canonical(Project()->rootPath, error);
    if (error) return {};
    for (const auto& component : relative)
    {
        path /= component;
        if (fs::is_symlink(path, error) || error || fs::canonical(path, error) != path || error) return {};
    }
    if (!fs::is_regular_file(path, error) || error || fs::file_size(path, error) > limit || error) return {};
    auto source = ReadDocumentBytes(path, error);
    if (error) return {};
    return source;
}

bool EditorDocumentWorkspace::IsImportedModelId(std::string_view id)
{
    return ModelFormatForId(id) != nullptr;
}

bool EditorDocumentWorkspace::HasImportedModel(const std::string& id) const
{
    if (!IsImportedModelId(id)) return false;
    // Decoded RGBA, vertices and indices can exceed the size of the original file.
    const auto model = Json::parse(ReadRegisteredModel(id, 48U * 1024U * 1024U), nullptr, false);
    if (!model.is_object() || !model.contains("assetId") || model["assetId"] != id ||
        !model.contains("kind") || model["kind"] != "static-model" ||
        !model.contains("schemaVersion") || model["schemaVersion"] != 1 ||
        !model.contains("material") || !model["material"].is_object() || !model.contains("geometry")) return false;
    const auto& mesh = model["geometry"];
    return mesh.contains("verticesF32") && mesh["verticesF32"].is_string() &&
           mesh.contains("indicesU32") && mesh["indicesU32"].is_string();
}

std::optional<EditorDocumentWorkspace::Drawing>
EditorDocumentWorkspace::OpenDrawing(const std::string& id) const
{
    Drawing drawing;
    drawing.source = ReadRegisteredModel(id, 1024U * 1024U);
    bool studio = false;
    if (drawing.source.empty() || !IsProfileModel(id, drawing.source, &studio)) return {};
    if (!studio)
    {
        drawing.copyOnly = true;
        return drawing;
    }

    // Count either half of the appearance, including saved references
    // removed in memory but still in the scene on disk.
    const auto uses = [&](const std::string& text)
    {
        return text.find("\"" + id + ".mesh\"") != std::string::npos ||
               text.find("\"" + id + ".material\"") != std::string::npos;
    };
    std::error_code error;
    for (const auto& scene : scenes_)
    {
        if (scene->CheckExternalChange() != DocumentExternalChangeState::Unchanged)
            drawing.copyOnly = true;
        for (const auto& entity : scene->Entities())
            for (const auto& component : entity.components)
                if (component.type == "MeshRenderer" && uses(component.canonicalProperties))
                    drawing.copyOnly = true;
        if (scene->Snapshot().dirty &&
            (uses(ReadDocumentBytes(scene->Snapshot().canonicalSourcePath, error)) || error))
            drawing.copyOnly = true;
    }
    return drawing;
}

std::string EditorDocumentWorkspace::SaveDrawing(const std::string& id, const std::string& previous,
                                                 const std::string& source)
{
    if (!Project() || !projectSource_ || projectSource_->Snapshot().dirty ||
        projectSource_->CheckExternalChange() != DocumentExternalChangeState::Unchanged)
        return "Save or reload the project before saving this drawing.";
    bool studio = false;
    if (!IsDrawingId(id) || source.size() > 1024 * 1024 || !IsProfileModel(id, source, &studio))
        return "This drawing is not a project model.";
    if (previous.empty())
    {
        if (OpenDrawing(id)) return "A drawing with this name already exists. Choose another name.";
        if (studio) return RegisterStaticModel(id, source);
        // Mark the local derivative, keeping the original author, license and origin.
        auto copy = Json::parse(source);
        auto& origin = copy["provenance"]["origin"];
        origin = "Saga Studio drawing from " + origin.get<std::string>();
        const auto bytes = copy.dump(2) + "\n";
        if (bytes.size() > 1024 * 1024) return "The copied drawing is too large.";
        return RegisterStaticModel(id, bytes);
    }
    const auto current = OpenDrawing(id);
    if (!current || current->source != previous)
        return "The drawing changed outside this window. Reopen it to see the new version.";
    if (current->copyOnly) return "Reopen this drawing to make a separate copy.";
    if (previous == source) return {};
    const auto file = std::filesystem::path(Project()->rootPath) / "Content" / "Models" / id / "model.asset.json";
    std::error_code error;
    if (!AtomicWriteDocument(file, source, id + "-" + HashDocumentBytes(source), error))
        return "Couldn't save the drawing. The previous file is unchanged.";
    MarkChanged();
    return {};
}

std::string EditorDocumentWorkspace::UnregisterStaticModel(const std::string& id)
{
    namespace fs = std::filesystem;
    if (!IsOpen() || !projectSource_) return "Open a project first.";
    if (projectSource_->Snapshot().dirty) return "Save the project before removing a model.";
    for (const auto& scene : scenes_)
        for (const auto& entity : scene->Entities())
            for (const auto& component : entity.components)
                if (component.type == "MeshRenderer" &&
                    component.canonicalProperties.find("\"" + id + ".mesh\"") != std::string::npos)
                    return "The " + scene->SceneId() + " scene still shows " + id + ".";
    Json manifest = Json::parse(projectSource_->Text(), nullptr, false);
    if (!manifest.is_object() || !manifest.contains("assets") || !manifest["assets"].is_array())
        return "The project file could not be read.";
    const auto relative = fs::path("Content") / "Models" / id / "model.asset.json";
    const Json reference = {{"id", id}, {"kind", "static-model"}, {"path", relative.generic_string()}};
    auto& assets = manifest["assets"];
    const auto found = std::find(assets.begin(), assets.end(), reference);
    if (found == assets.end()) return id + " is not a model the Kit added.";
    assets.erase(found);
    if (!projectSource_->ReplaceText(manifest.dump(2) + "\n") ||
        projectSource_->Save() != DocumentSaveStatus::Saved)
    {
        if (projectSource_->Snapshot().dirty) (void)projectSource_->Reload();
        return "Couldn't take " + id + " out of the project file.";
    }
    std::error_code error;
    const auto folder = fs::path(Project()->rootPath) / relative.parent_path();
    fs::remove(folder / relative.filename(), error);
    fs::remove(folder, error);
    manager_->ForgetAssetSource(id);
    listing_.erase(std::remove_if(listing_.begin(), listing_.end(), [&id](const ProjectSourceEntry& entry)
        { return entry.kind == "static-model" && entry.id == id; }), listing_.end());
    MarkChanged();
    return {};
}

bool EditorDocumentWorkspace::IsStaticModelId(std::string_view id)
{
    return !id.empty() && id.front() != '.' && id.back() != '.' && !id.starts_with("saga.primitive.") &&
           id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") ==
               std::string_view::npos;
}

std::string EditorDocumentWorkspace::RegisterStaticModel(const std::string& id, const std::string& bytes)
{
    return RegisterStaticModels({{id, bytes}});
}

std::string EditorDocumentWorkspace::RegisterStaticModels(const std::map<std::string, std::string_view>& sources,
                                                           const std::function<std::string()>& place)
{
    namespace fs = std::filesystem;
    if (sources.empty()) return place ? place() : std::string{};
    if (!IsOpen() || !projectSource_) return "Open a project first.";
    if (projectSource_->Snapshot().dirty) return "Save the project before adding a model.";
    if (projectSource_->CheckExternalChange() != DocumentExternalChangeState::Unchanged)
        return "Reload the project before adding a model.";

    Json manifest = Json::parse(projectSource_->Text(), nullptr, false);
    if (!manifest.is_object() || (manifest.contains("assets") && !manifest["assets"].is_array()))
        return "The project file could not be read.";
    std::error_code error;
    const auto root = fs::canonical(Project()->rootPath, error);
    if (error) return "The project folder could not be opened.";

    const auto sameBytes = [](const fs::path& path, std::string_view bytes)
    {
        std::error_code ec;
        return fs::is_regular_file(path, ec) && !ec && fs::file_size(path, ec) == bytes.size() && !ec &&
               ReadDocumentBytes(path, ec) == bytes && !ec;
    };
    // Verify the complete set before creating files. Only a matching registration
    // AND matching bytes allow reuse. A scene or script can also own an id.
    struct Pending
    {
        std::string id;
        fs::path relative;
        std::string_view bytes;
    };
    std::vector<Pending> pending;
    for (const auto& [id, bytes] : sources)
    {
        if (!IsStaticModelId(id) || bytes.empty()) return "Invalid model source.";

        const auto relative = fs::path("Content") / "Models" / id / "model.asset.json";
        const Json reference = {{"id", id}, {"kind", "static-model"}, {"path", relative.generic_string()}};
        bool registered = false;
        for (const auto& [key, value] : manifest.items())
        {
            if (!value.is_array()) continue;
            for (const auto& item : value)
            {
                if (!item.is_object()) continue;
                if (item.contains("id") && item["id"] == id)
                {
                    if (key != "assets" || registered || item != reference)
                        return "The project already uses the id " + id + ".";
                    registered = true;
                }
                else if (item.contains("path") && item["path"] == relative.generic_string())
                    return "Another source uses " + relative.generic_string() + ".";
            }
        }
        if (!registered)
        {
            pending.push_back({id, relative, bytes});
            manifest["assets"].push_back(reference);
            continue;
        }
        auto path = root;
        for (const auto& component : relative)
        {
            path /= component;
            if (fs::is_symlink(path, error) || error || fs::canonical(path, error) != path || error)
                return "Cannot use " + id + ". Check its model file and folder.";
        }
        if (!sameBytes(path, bytes))
            return "The model source for " + id + " is missing or has changed. No files were replaced.";
    }
    if (pending.empty()) return place ? place() : std::string{};

    // Remember only paths created here. The model bytes stay owned by the
    // caller for this synchronous registration, including any rollback.
    struct Created
    {
        fs::path path;
        std::string_view bytes; // Empty for directories.
    };
    std::vector<Created> created;
    const auto rollback = [&](std::string problem)
    {
        for (auto it = created.rbegin(); it != created.rend(); ++it)
        {
            std::error_code cleanup;
            const auto& path = it->path;
            if (fs::canonical(path, cleanup) != path || cleanup ||
                !(it->bytes.empty() ? fs::is_directory(path, cleanup) : sameBytes(path, it->bytes)))
            {
                problem += " Kept changed path " + path.generic_string() + ".";
                continue;
            }
            fs::remove(path, cleanup);
            if (cleanup) problem += " Couldn't remove " + path.generic_string() + ".";
        }
        return problem;
    };
    for (const auto& model : pending)
    {
        const auto path = root / model.relative;
        auto folder = root;
        for (const auto& component : model.relative.parent_path())
        {
            folder /= component;
            const bool made = fs::create_directory(folder, error);
            if (error || (!made && folder == path.parent_path()))
                return rollback("Cannot create " + model.relative.generic_string() + " without replacing files.");
            if (made) created.push_back({folder, {}});
            if (fs::is_symlink(folder, error) || error || fs::canonical(folder, error) != folder || error)
                return rollback("The model folder must be inside the project and cannot be a link.");
        }
        std::ofstream output(path, std::ios::binary);
        if (!output) return rollback("Couldn't create " + model.relative.generic_string() + ".");
        output.write(model.bytes.data(), static_cast<std::streamsize>(model.bytes.size()));
        output.close();
        if (!output)
        {
            fs::remove(path, error);
            return rollback("Couldn't write " + model.relative.generic_string() + ".");
        }
        created.push_back({path, model.bytes});
    }
    auto* project = projectSource_.get();
    const auto original = place ? project->Text() : std::string{};
    const auto updated = manifest.dump(2) + "\n";
    // ReplaceText and Save both notify observers synchronously. Do not save
    // through a replacement document or overwrite a different pending edit.
    const auto saveManifest = [&](const std::string& text)
    {
        if (!project->ReplaceText(text) || projectSource_.get() != project || project->Text() != text)
            return false;
        if (project->Save() == DocumentSaveStatus::Saved) return true;
        if (projectSource_.get() == project && project->Snapshot().dirty && project->Text() == text)
            (void)project->Reload();
        return false;
    };
    if (!saveManifest(updated)) return rollback("Couldn't add the models to the project file.");
    if (projectSource_.get() != project || project->Snapshot().dirty || project->Text() != updated)
        return "The project changed. Check its model entries before retrying.";
    // Scene validation can still reject the tree. Keep the file journal until
    // placement succeeds, before publishing new entries to the source list.
    if (place)
    {
        auto problem = place();
        if (!problem.empty())
        {
            if (projectSource_.get() != project || project->Snapshot().dirty || project->Text() != updated ||
                project->CheckExternalChange() != DocumentExternalChangeState::Unchanged)
                return problem + " The project changed. Check the model entries before retrying.";
            if (!saveManifest(original))
                return problem + " Couldn't restore the project file. The model files were kept.";
            return rollback(std::move(problem));
        }
        if (projectSource_.get() != project) return "The project changed during placement.";
    }
    for (const auto& model : pending)
    {
        manager_->RecordAssetSource(model.id, model.relative);
        listing_.push_back({model.id, "static-model", model.relative, ProjectSourceClassification::SourceTruth});
    }
    std::sort(listing_.begin(), listing_.end(), [](const auto& left, const auto& right)
    {
        return left.relativePath.generic_string() < right.relativePath.generic_string();
    });
    MarkChanged();
    return {};
}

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
    // The requested path may use a Windows short name or a different
    // separator. Compare the same canonical keys for new and open scripts.
    const auto position = std::upper_bound(scripts_.begin(), scripts_.end(),
        created->Snapshot().canonicalSourcePath,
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

std::string EditorDocumentWorkspace::DeleteScript(const CSharpSourceDocument& script)
{
    if (!IsOpen()) return "Open a project first.";
    const auto found = std::find_if(scripts_.begin(), scripts_.end(),
        [&](const auto& candidate) { return candidate.get() == &script; });
    if (found == scripts_.end()) return "That script is not part of this project.";
    const auto& project = manager_->GetCurrentProject();
    const auto path = script.Snapshot().canonicalSourcePath;
    // Resolve the listing key while the original script still exists.
    std::error_code lookupError;
    const auto relative = std::filesystem::relative(path, project.rootPath, lookupError).generic_string();
    if (lookupError) return "The script path could not be resolved.";
    const auto folder = std::filesystem::path(project.rootPath) / ".saga" / "user" / "deleted-scripts";
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error) return "The folder for deleted scripts could not be made.";
    // A script deleted before under the same name keeps its copy.
    auto target = folder / path.filename();
    for (int number = 2; std::filesystem::exists(target, error) && number < 1000; ++number)
        target = folder / (path.stem().string() + " " + std::to_string(number) + path.extension().string());
    if (std::filesystem::exists(path, error))
    {
        std::filesystem::rename(path, target, error);
        if (error)
        {
            // Another drive or a locked file: copy, then remove.
            error.clear();
            std::filesystem::copy_file(path, target, error);
            if (error) return "The script's file could not be moved.";
            std::filesystem::remove(path, error);
            if (error)
            {
                std::filesystem::remove(target, error);
                return "The script's file is in use and could not be deleted.";
            }
        }
    }
    (void)(*found)->DiscardRecovery();
    listing_.erase(std::remove_if(listing_.begin(), listing_.end(),
        [&](const auto& entry) { return entry.relativePath.generic_string() == relative; }), listing_.end());
    deletedScripts_.push_back(std::move(*found));
    scripts_.erase(found);
    MarkChanged();
    return {};
}

bool EditorDocumentWorkspace::HasDirtyDocuments() const
{
    if (projectSource_ && projectSource_->Snapshot().dirty) return true;
    const auto anyDirty = [](const auto& documents)
    {
        return std::any_of(documents.begin(), documents.end(),
            [](const auto& document) { return document->Snapshot().dirty; });
    };
    return anyDirty(scenes_) || anyDirty(scripts_) || anyDirty(inputs_);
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

bool EditorDocumentWorkspace::FlushRecoveryCopies()
{
    bool ok = true;
    ForEachDocument(projectSource_.get(), scenes_, scripts_, inputs_,
        [&ok](auto& document)
        {
            document.FlushRecovery();
            if (document.Recovery().status == DocumentRecoveryStatus::IoFailure)
                ok = false;
        });
    return ok;
}

bool EditorDocumentWorkspace::DiscardRecoveryCopies()
{
    bool ok = true;
    ForEachDocument(projectSource_.get(), scenes_, scripts_, inputs_,
        [&ok](auto& document)
        {
            if (LeftBehind(document) && !document.DiscardOfferedRecovery())
                ok = false;
        });
    return ok;
}

bool EditorDocumentWorkspace::DiscardDirtyRecoveryCopies()
{
    bool ok = true;
    ForEachDocument(projectSource_.get(), scenes_, scripts_, inputs_,
        [&ok](auto& document)
        {
            if (document.Snapshot().dirty && !document.DiscardRecovery())
                ok = false;
        });
    return ok;
}

void EditorDocumentWorkspace::RestoreDiscardedRecoveryCopies()
{
    ForEachDocument(projectSource_.get(), scenes_, scripts_, inputs_,
        [](auto& document) { document.RestoreDiscardedRecovery(); });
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
