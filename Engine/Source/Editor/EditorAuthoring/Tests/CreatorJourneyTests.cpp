// SPDX-License-Identifier: MPL-2.0
//
// The first creator's day, without a window: make a project, build a small
// scene, save, close, come back "the next day", find everything as it was,
// keep editing, and press Play. Each step is something the editor's own
// commands do; nothing here writes project files by hand.

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Play/RuntimeProcessController.h"
#include "SagaEditor/Project/SagaProjectKitClient.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>

namespace
{
std::filesystem::path BuildBin(const char* name)
{
    return std::filesystem::path(SAGA_BUILD_ROOT) / "bin" / name;
}

SagaEditor::EditorDocumentWorkspace MakeWorkspace()
{
    return SagaEditor::EditorDocumentWorkspace(
        std::make_shared<SagaEditor::SagaProjectKitClient>(
            SagaEditor::ResolveEditorToolchain(BuildBin("Saga")).managedRuntime,
            std::chrono::minutes(2)));
}

const SagaEditor::SceneEntityReadModel* FindByName(SagaEditor::SceneDocument& scene,
                                                   const std::string& name)
{
    for (const auto& entity : scene.Entities())
        if (entity.name == name) return &entity;
    return nullptr;
}

bool HasComponent(const SagaEditor::SceneEntityReadModel& entity, const std::string& type)
{
    return std::any_of(entity.components.begin(), entity.components.end(),
        [&](const auto& component) { return component.type == type; });
}

/// Presses Play, lets the game run for half a second once it is up, presses
/// Stop, and returns how the session ended.
SagaEditor::RuntimeProcessSnapshot PlayBriefly(SagaEditor::EditorDocumentWorkspace& workspace,
                                               const std::string& sessionId)
{
    SagaEditor::RuntimeProcessLaunchRequest request;
    request.playSessionId = sessionId;
    request.runtimeExecutable = BuildBin("SagaRuntime");
    request.headless = true;
    request.startupTimeout = std::chrono::seconds(60);
    request.runtimeTimeout = std::chrono::seconds(60);
    SagaEditor::RuntimeProcessController controller;
    if (!controller.Start(workspace, request)) return controller.Snapshot();

    using State = SagaEditor::RuntimePlayState;
    const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(90);
    for (auto state = controller.Snapshot().state;
         (state == State::Preparing || state == State::Starting) &&
         std::chrono::steady_clock::now() < giveUp;
         state = controller.Snapshot().state)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    if (controller.Snapshot().state == State::Running)
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    controller.Stop();
    controller.Shutdown();
    return controller.Snapshot();
}

std::string FirstDiagnostic(const std::vector<SagaEditor::DocumentDiagnostic>& diagnostics)
{
    return diagnostics.empty() ? std::string{}
        : diagnostics.front().code + ": " + diagnostics.front().message;
}
} // namespace

TEST(CreatorJourneyTests, SceneBuiltOnDayOneReopensUnchangedAndPlays)
{
    const auto parent = std::filesystem::temp_directory_path() / ("saga-creator-day-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(parent);
    std::filesystem::path manifest;
    const SagaEditor::SceneTransformReadModel moved{
        {2.0, 0.5, -3.0}, SagaEditor::EulerDegreesToRotation({0.0, 45.0, 0.0}), {1.0, 2.0, 1.0}};

    // Day one: new project, a red tower and a light, saved.
    {
        auto workspace = MakeWorkspace();
        const auto created = workspace.CreateProject(SagaEditor::MakeProjectTemplateRequest(
            SagaEditor::ProjectTemplateId::Empty, parent / "MyFirstGame", "My First Game",
            BuildBin("Saga")));
        ASSERT_TRUE(created.passed) << FirstDiagnostic(created.diagnostics);
        manifest = created.project.manifestPath;
        auto* scene = workspace.ActiveScene();
        ASSERT_NE(scene, nullptr);
        const auto entitiesAtStart = scene->Entities().size();

        SagaEditor::UndoRedoStack journal;
        SagaEditor::SceneDocumentTransaction edit(*scene, journal);
        const auto tower = edit.CreateEntity("Cube", std::nullopt,
                                             SagaEditor::FindSceneObjectPreset("cube")->componentsJson);
        ASSERT_TRUE(tower.has_value());
        ASSERT_TRUE(edit.RenameEntity(*tower, "Tower"));
        ASSERT_TRUE(edit.SetTransform(*tower, moved));
        const auto lamp = edit.CreateEntity("Lamp", std::nullopt,
                                            SagaEditor::FindSceneObjectPreset("light")->componentsJson);
        ASSERT_TRUE(lamp.has_value());
        ASSERT_TRUE(edit.SetComponentProperty(*lamp, "DirectionalLight", "intensity", "3"));
        // A mistake, undone before saving, must not reach the file.
        const auto mistake = edit.CreateEntity("Mistake", std::nullopt, "[]");
        ASSERT_TRUE(mistake.has_value());
        journal.Undo();

        EXPECT_EQ(scene->Entities().size(), entitiesAtStart + 2);
        ASSERT_FALSE(workspace.DirtyDocumentIds().empty()) << "edits must mark the scene unsaved";
        ASSERT_TRUE(workspace.SaveAll());
        EXPECT_TRUE(workspace.DirtyDocumentIds().empty());
        workspace.Close();
    }

    // Day two: open the saved project in a fresh editor.
    auto workspace = MakeWorkspace();
    ASSERT_TRUE(workspace.OpenProject(manifest)) << FirstDiagnostic(workspace.LastOpenDiagnostics());
    auto* scene = workspace.ActiveScene();
    ASSERT_NE(scene, nullptr);
    EXPECT_TRUE(workspace.DirtyDocumentIds().empty()) << "opening must not change anything";

    const auto* tower = FindByName(*scene, "Tower");
    ASSERT_NE(tower, nullptr) << "the renamed cube was not saved";
    ASSERT_TRUE(tower->transform.has_value());
    for (int axis = 0; axis < 3; ++axis)
    {
        EXPECT_NEAR(tower->transform->position[axis], moved.position[axis], 1e-6);
        EXPECT_NEAR(tower->transform->scale[axis], moved.scale[axis], 1e-6);
    }
    EXPECT_NEAR(SagaEditor::RotationToEulerDegrees(tower->transform->rotation)[1], 45.0, 1e-4);
    EXPECT_TRUE(HasComponent(*tower, "MeshRenderer"));

    const auto* lamp = FindByName(*scene, "Lamp");
    ASSERT_NE(lamp, nullptr);
    const auto light = std::find_if(lamp->components.begin(), lamp->components.end(),
        [](const auto& component) { return component.type == "DirectionalLight"; });
    ASSERT_NE(light, lamp->components.end());
    EXPECT_DOUBLE_EQ(nlohmann::json::parse(light->canonicalProperties).at("intensity").get<double>(), 3.0)
        << light->canonicalProperties;
    EXPECT_EQ(FindByName(*scene, "Mistake"), nullptr) << "an undone edit was saved";

    // Keep working on day two, then press Play.
    {
        SagaEditor::UndoRedoStack journal;
        SagaEditor::SceneDocumentTransaction edit(*scene, journal);
        const auto towerId = tower->entityId;
        const auto copy = edit.DuplicateEntity(towerId);
        ASSERT_TRUE(copy.has_value());
        ASSERT_TRUE(workspace.SaveAll());
    }

    const auto played = PlayBriefly(workspace, "creator-day-two");
    ASSERT_EQ(played.state, SagaEditor::RuntimePlayState::Completed)
        << played.diagnosticCode << ": " << played.message;
    ASSERT_TRUE(played.runtimeResult.has_value());
    EXPECT_TRUE(played.runtimeResult->Successful());
    EXPECT_TRUE(played.runtimeResult->runtimeDiagnostics.empty());
    EXPECT_GT(played.runtimeResult->framesExecuted, 1u);

    workspace.Close();
    std::error_code ignored;
    std::filesystem::remove_all(parent, ignored);
}
