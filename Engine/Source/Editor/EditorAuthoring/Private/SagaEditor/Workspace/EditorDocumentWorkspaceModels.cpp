// SPDX-License-Identifier: MPL-2.0
/// @file EditorDocumentWorkspaceModels.cpp
/// @brief The workspace's imported models and drawings: reading, opening,
///        saving and registering them.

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
    const auto model = Json::parse(ReadRegisteredModel(id, kMaxImportedModelBytes), nullptr, false);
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
                if ((component.type == "MeshRenderer" &&
                     component.canonicalProperties.find("\"" + id + ".mesh\"") != std::string::npos) ||
                    (component.type == "CharacterAnimation" &&
                     component.canonicalProperties.find("\"" + id + ".rig\"") != std::string::npos))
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

} // namespace SagaEditor
