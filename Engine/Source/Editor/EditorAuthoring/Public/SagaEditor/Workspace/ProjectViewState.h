// SPDX-License-Identifier: MPL-2.0
/// @file ProjectViewState.h
/// @brief Per-project editor view state that is personal, not source.
///
/// Saga remembers where the creator was looking when they closed a project
/// and puts them back there next time. The state lives in the project's
/// personal folder (.saga/user/editor-view.json), which is never tracked.

#pragma once

#include <array>
#include <filesystem>
#include <map>
#include <optional>
#include <string>

namespace SagaEditor
{

/// An orbit camera pose of the world viewport.
struct ViewportCameraPose
{
    std::array<float, 3> pivot{0.0f, 1.0f, 0.0f};
    float orbitRadius = 10.0f;
    double yawRadians = 0.0;
    double pitchRadians = -0.25;

    friend bool operator==(const ViewportCameraPose&, const ViewportCameraPose&) = default;
};

struct ProjectViewState
{
    std::optional<ViewportCameraPose> camera;
};

/// A named projection plus the zoom and clipping distance used by framing.
struct CameraBookmark
{
    ViewportCameraPose pose;
    std::string view = "perspective";
    float orthoHalfHeight = 5.0f;
    float farPlane = 5000.0f;

    friend bool operator==(const CameraBookmark&, const CameraBookmark&) = default;
};

/// Personal views are independent for each scene and dimension.
using CameraBookmarks = std::map<int, CameraBookmark>;
inline constexpr int FirstCameraBookmark = 4;
inline constexpr int LastCameraBookmark = 9;

[[nodiscard]] CameraBookmarks LoadCameraBookmarks(const std::filesystem::path& projectRoot,
    const std::string& sceneId, bool planar);

/// Replace one numbered view, or pass nullopt to clear it.
[[nodiscard]] bool SaveCameraBookmark(const std::filesystem::path& projectRoot,
    const std::string& sceneId, bool planar, int number, const std::optional<CameraBookmark>& value);

/// Where the view state of the project rooted at `projectRoot` is kept.
[[nodiscard]] std::filesystem::path ProjectViewStatePath(
    const std::filesystem::path& projectRoot);

/// Reads the view state; empty fields when there is none or it is unreadable.
[[nodiscard]] ProjectViewState LoadProjectViewState(
    const std::filesystem::path& projectRoot);

/// Writes the view state atomically. False when it could not be written.
bool SaveProjectViewState(const std::filesystem::path& projectRoot,
                          const ProjectViewState& state);

} // namespace SagaEditor
