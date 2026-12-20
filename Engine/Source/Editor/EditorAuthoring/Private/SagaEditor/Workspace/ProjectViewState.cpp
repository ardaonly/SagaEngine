// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Workspace/ProjectViewState.h"

#include "SagaEditor/Documents/Document.h"

#include <nlohmann/json.hpp>

#include <cmath>

namespace SagaEditor
{
namespace
{
bool Finite(const ViewportCameraPose& pose)
{
    for (const float value : pose.pivot)
        if (!std::isfinite(value)) return false;
    return std::isfinite(pose.orbitRadius) && pose.orbitRadius > 0.0f &&
        std::isfinite(pose.yawRadians) && std::isfinite(pose.pitchRadians);
}

using Json = nlohmann::json;

std::array<std::string, 3> BookmarkPath(const std::string& sceneId, bool planar)
{
    return {"cameraBookmarks", sceneId, planar ? "2d" : "3d"};
}

bool ValidBookmark(const CameraBookmark& value, bool planar)
{
    const bool validView = value.view == "front" || (!planar &&
        (value.view == "perspective" || value.view == "top" || value.view == "right"));
    return validView && Finite(value.pose) &&
        std::isfinite(value.orthoHalfHeight) && value.orthoHalfHeight > 0.0f &&
        std::isfinite(value.farPlane) && value.farPlane > 0.05f;
}

Json WritePose(const ViewportCameraPose& pose)
{
    return {{"pivot", pose.pivot}, {"orbitRadius", pose.orbitRadius},
            {"yawRadians", pose.yawRadians}, {"pitchRadians", pose.pitchRadians}};
}

std::optional<ViewportCameraPose> ReadPose(const Json& value)
{
    try
    {
        const auto& pivot = value.at("pivot");
        if (!pivot.is_array() || pivot.size() != 3) return {};
        for (const auto& item : pivot) if (!item.is_number()) return {};
        ViewportCameraPose pose;
        pose.pivot = pivot.get<std::array<float, 3>>();
        pose.orbitRadius = value.at("orbitRadius").get<float>();
        pose.yawRadians = value.at("yawRadians").get<double>();
        pose.pitchRadians = value.at("pitchRadians").get<double>();
        if (Finite(pose)) return pose;
    }
    catch (const Json::exception&) {}
    return {};
}

// Merge each write into the latest file so closing a viewport keeps saved views.
// Only a missing file may be initialized. Preserve unreadable or newer files.
std::optional<Json> ReadViewFile(const std::filesystem::path& root)
{
    if (root.empty()) return {};
    const auto path = ProjectViewStatePath(root);
    std::error_code error;
    if (!std::filesystem::exists(path, error))
    {
        if (error) return {};
        return Json{{"schemaVersion", 1}};
    }
    const auto bytes = ReadDocumentBytes(path, error);
    if (error) return {};
    auto json = Json::parse(bytes, nullptr, false);
    if (!json.is_object() || !json.contains("schemaVersion") ||
        !json.at("schemaVersion").is_number_integer() || json.at("schemaVersion") != 1) return {};
    return json;
}

bool WriteViewFile(const std::filesystem::path& root, const Json& json)
{
    const auto path = ProjectViewStatePath(root);
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) return false;
    return AtomicWriteDocument(path, json.dump(2) + "\n", "editor-view", error);
}
} // namespace

std::filesystem::path ProjectViewStatePath(const std::filesystem::path& projectRoot)
{
    return projectRoot / ".saga" / "user" / "editor-view.json";
}

ProjectViewState LoadProjectViewState(const std::filesystem::path& projectRoot)
{
    ProjectViewState state;
    const auto json = ReadViewFile(projectRoot);
    if (json && json->contains("viewportCamera"))
        state.camera = ReadPose(json->at("viewportCamera"));
    return state;
}

bool SaveProjectViewState(const std::filesystem::path& projectRoot,
                          const ProjectViewState& state)
{
    auto json = ReadViewFile(projectRoot);
    if (!json) return false;
    if (state.camera && Finite(*state.camera))
        (*json)["viewportCamera"] = WritePose(*state.camera);
    else json->erase("viewportCamera");
    return WriteViewFile(projectRoot, *json);
}

CameraBookmarks LoadCameraBookmarks(const std::filesystem::path& projectRoot,
    const std::string& sceneId, bool planar)
{
    CameraBookmarks result;
    const auto json = ReadViewFile(projectRoot);
    if (!json || sceneId.empty()) return result;
    const Json* group = &*json;
    for (const auto& key : BookmarkPath(sceneId, planar))
    {
        if (!group->contains(key)) return result;
        group = &group->at(key);
    }
    for (int number = FirstCameraBookmark; number <= LastCameraBookmark; ++number)
    {
        const auto entry = group->find(std::to_string(number));
        if (entry == group->end()) continue;
        const auto pose = ReadPose(*entry);
        if (!pose) continue;
        try
        {
            CameraBookmark value{*pose, entry->at("view").get<std::string>(),
                entry->at("orthoHalfHeight").get<float>(), entry->at("farPlane").get<float>()};
            if (ValidBookmark(value, planar)) result.emplace(number, value);
        }
        catch (const Json::exception&) {} // A damaged entry does not hide its neighbours.
    }
    return result;
}

bool SaveCameraBookmark(const std::filesystem::path& projectRoot,
    const std::string& sceneId, bool planar, int number, const std::optional<CameraBookmark>& value)
{
    if (sceneId.empty() || number < FirstCameraBookmark || number > LastCameraBookmark ||
        (value && !ValidBookmark(*value, planar))) return false;
    auto json = ReadViewFile(projectRoot);
    if (!json) return false;
    Json* group = &*json;
    for (const auto& key : BookmarkPath(sceneId, planar))
    {
        if (!group->contains(key))
        {
            if (!value) return true;
            (*group)[key] = Json::object();
        }
        group = &group->at(key);
        if (!group->is_object()) return false;
    }
    const auto name = std::to_string(number);
    if (value)
    {
        auto entry = WritePose(value->pose);
        entry["view"] = value->view;
        entry["orthoHalfHeight"] = value->orthoHalfHeight;
        entry["farPlane"] = value->farPlane;
        (*group)[name] = entry;
    }
    else if (!group->erase(name)) return true;
    return WriteViewFile(projectRoot, *json);
}

} // namespace SagaEditor
