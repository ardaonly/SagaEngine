// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Workspace/ProjectViewState.h"

#include <gtest/gtest.h>

#include <chrono>
#include <fstream>

namespace
{
namespace fs = std::filesystem;

fs::path TempProject()
{
    const auto root = fs::temp_directory_path() / ("saga-view-state-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);
    return root;
}
} // namespace

TEST(ProjectViewStateTests, CameraPoseRoundTripsThroughThePersonalFolder)
{
    const auto root = TempProject();
    SagaEditor::ProjectViewState state;
    state.camera = SagaEditor::ViewportCameraPose{{2.0f, 0.5f, -3.0f}, 7.5f, 1.25, -0.4};

    ASSERT_TRUE(SagaEditor::SaveProjectViewState(root, state));
    EXPECT_EQ(SagaEditor::ProjectViewStatePath(root), root / ".saga/user/editor-view.json");
    const auto loaded = SagaEditor::LoadProjectViewState(root);
    ASSERT_TRUE(loaded.camera.has_value());
    EXPECT_EQ(*loaded.camera, *state.camera);
    fs::remove_all(root);
}

TEST(ProjectViewStateTests, BookmarksStayLocalToTheSceneAndSurviveSavingTheLastCamera)
{
    const auto root = TempProject();
    SagaEditor::CameraBookmark first;
    first.pose = {{2.f, -1.f, 8.f}, 61.f, .45, -.2};
    first.farPlane = 8200.f;
    auto second = first;
    second.view = "front";
    second.orthoHalfHeight = 12.75f;
    ASSERT_TRUE(SagaEditor::SaveCameraBookmark(root, "main", false, 4, first));
    ASSERT_TRUE(SagaEditor::SaveCameraBookmark(root, "main", true, 4, second));
    ASSERT_TRUE(SagaEditor::SaveCameraBookmark(root, "other", false, 4, second));
    ASSERT_TRUE(SagaEditor::SaveCameraBookmark(root, "main", false, 9, second));
    SagaEditor::ProjectViewState state;
    state.camera = SagaEditor::ViewportCameraPose{};
    ASSERT_TRUE(SagaEditor::SaveProjectViewState(root, state));
    const auto saved = SagaEditor::LoadCameraBookmarks(root, "main", false);
    ASSERT_EQ(saved.size(), 2u);
    EXPECT_EQ(saved.at(4), first);
    EXPECT_EQ(saved.at(9), second);
    ASSERT_TRUE(SagaEditor::SaveCameraBookmark(root, "main", false, 4, second));
    const auto replaced = SagaEditor::LoadCameraBookmarks(root, "main", false);
    EXPECT_EQ(replaced.at(4), second);
    ASSERT_TRUE(SagaEditor::SaveCameraBookmark(root, "main", false, 4, std::nullopt));
    EXPECT_EQ(SagaEditor::LoadCameraBookmarks(root, "main", false).count(4), 0u);
    const auto flat = SagaEditor::LoadCameraBookmarks(root, "main", true);
    const auto other = SagaEditor::LoadCameraBookmarks(root, "other", false);
    EXPECT_EQ(flat.at(4), second);
    EXPECT_EQ(other.at(4), second);
    EXPECT_EQ(SagaEditor::LoadProjectViewState(root).camera, state.camera);
    fs::remove_all(root);
}

TEST(ProjectViewStateTests, InvalidBookmarkDoesNotHideGoodViewsOrOverwriteNewerSettings)
{
    const auto root = TempProject();
    SagaEditor::CameraBookmark view;
    EXPECT_FALSE(SagaEditor::SaveCameraBookmark(root, "main", true, 4, view));
    EXPECT_FALSE(SagaEditor::SaveCameraBookmark(root, "main", false, 3, view));
    view.orthoHalfHeight = 0.f;
    EXPECT_FALSE(SagaEditor::SaveCameraBookmark(root, "main", false, 4, view));
    fs::create_directories(root / ".saga/user");
    const auto path = SagaEditor::ProjectViewStatePath(root);
    std::ofstream(path) << R"({"schemaVersion":1,"cameraBookmarks":{"main":{"3d":{
        "4":{"pivot":[]},
        "5":{"pivot":[1,2,3],"orbitRadius":7,"yawRadians":0,"pitchRadians":0,
             "view":"right","orthoHalfHeight":2,"farPlane":5000}}}}})";
    const auto loaded = SagaEditor::LoadCameraBookmarks(root, "main", false);
    ASSERT_EQ(loaded.size(), 1u);
    EXPECT_EQ(loaded.at(5).view, "right");
    const std::string future = R"({"schemaVersion":2,"userNotes":"keep"})";
    std::ofstream(path) << future;
    EXPECT_FALSE(SagaEditor::SaveProjectViewState(root, {}));
    EXPECT_FALSE(SagaEditor::SaveCameraBookmark(root, "main", false, 5, std::nullopt));
    std::ifstream input(path);
    std::string line;
    std::getline(input, line);
    EXPECT_EQ(line, future);
    input.close();
    fs::remove_all(root);
}

TEST(ProjectViewStateTests, MissingOrBrokenStateGivesNoCamera)
{
    const auto root = TempProject();
    EXPECT_FALSE(SagaEditor::LoadProjectViewState(root).camera.has_value());
    fs::create_directories(root / ".saga/user");
    std::ofstream(root / ".saga/user/editor-view.json") << "{ not json";
    EXPECT_FALSE(SagaEditor::LoadProjectViewState(root).camera.has_value());
    std::ofstream(root / ".saga/user/editor-view.json", std::ios::trunc)
        << R"({"schemaVersion":1,"viewportCamera":{"pivot":[0,0,0],"orbitRadius":-1,"yawRadians":0,"pitchRadians":0}})";
    EXPECT_FALSE(SagaEditor::LoadProjectViewState(root).camera.has_value())
        << "a non-positive orbit radius is rejected";
    fs::remove_all(root);
}
