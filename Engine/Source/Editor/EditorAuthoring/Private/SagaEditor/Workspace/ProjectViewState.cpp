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
} // namespace

std::filesystem::path ProjectViewStatePath(const std::filesystem::path& projectRoot)
{
    return projectRoot / ".saga" / "user" / "editor-view.json";
}

ProjectViewState LoadProjectViewState(const std::filesystem::path& projectRoot)
{
    ProjectViewState state;
    std::error_code error;
    const auto bytes = ReadDocumentBytes(ProjectViewStatePath(projectRoot), error);
    if (error) return state;
    const auto json = nlohmann::json::parse(bytes, nullptr, false);
    if (!json.is_object() || json.value("schemaVersion", 0) != 1) return state;
    const auto camera = json.find("viewportCamera");
    if (camera == json.end() || !camera->is_object()) return state;
    try
    {
        ViewportCameraPose pose;
        pose.pivot = camera->at("pivot").get<std::array<float, 3>>();
        pose.orbitRadius = camera->at("orbitRadius").get<float>();
        pose.yawRadians = camera->at("yawRadians").get<double>();
        pose.pitchRadians = camera->at("pitchRadians").get<double>();
        if (Finite(pose)) state.camera = pose;
    }
    catch (const nlohmann::json::exception&)
    {
    }
    return state;
}

bool SaveProjectViewState(const std::filesystem::path& projectRoot,
                          const ProjectViewState& state)
{
    nlohmann::json json = {{"schemaVersion", 1}};
    if (state.camera && Finite(*state.camera))
        json["viewportCamera"] = {
            {"pivot", state.camera->pivot},
            {"orbitRadius", state.camera->orbitRadius},
            {"yawRadians", state.camera->yawRadians},
            {"pitchRadians", state.camera->pitchRadians},
        };
    const auto path = ProjectViewStatePath(projectRoot);
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) return false;
    return AtomicWriteDocument(path, json.dump(2) + "\n", "editor-view", error);
}

} // namespace SagaEditor
