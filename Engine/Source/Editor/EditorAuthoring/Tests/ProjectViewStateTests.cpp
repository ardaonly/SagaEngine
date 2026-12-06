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
