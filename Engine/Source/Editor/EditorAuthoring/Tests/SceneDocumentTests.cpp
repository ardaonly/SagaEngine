// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "TestSourceRoot.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <limits>
#include <string>

#ifndef SAGA_SOURCE_ROOT
#define SAGA_SOURCE_ROOT "."
#endif

TEST(SceneDocumentTests, OpensStarterArenaWithStableHierarchyAndComponents)
{
    const auto path = TestSourceRoot() /
        "Samples/StarterArena/Scenes/StarterArena.sagascene";
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    EXPECT_EQ(document.SceneId(), "starter-arena.scene");
    ASSERT_EQ(document.Entities().size(), 8U);
    const auto* door = document.FindEntity("door-root");
    ASSERT_NE(door, nullptr);
    ASSERT_TRUE(door->parentEntityId.has_value());
    EXPECT_EQ(*door->parentEntityId, "starter-arena");
    EXPECT_TRUE(door->transform.has_value());
}

TEST(SceneDocumentTests, InvalidTransformMutationDoesNotChangeDocument)
{
    const auto source = TestSourceRoot() /
        "Samples/StarterArena/Scenes/StarterArena.sagascene";
    const auto temp = std::filesystem::temp_directory_path() / "saga_scene_document_invalid.sagascene";
    std::filesystem::copy_file(source, temp, std::filesystem::copy_options::overwrite_existing);
    SagaEditor::SceneDocument document(temp);
    ASSERT_TRUE(document.Load());
    const auto revision = document.Snapshot().inMemoryRevision;
    auto transform = *document.FindEntity("door-root")->transform;
    transform.position[0] = std::numeric_limits<double>::infinity();
    EXPECT_FALSE(document.SetTransform("door-root", transform));
    EXPECT_EQ(document.Snapshot().inMemoryRevision, revision);
    std::filesystem::remove(temp);
}

TEST(SceneDocumentTests, RenameAndTransformParticipateInUndo)
{
    const auto source = TestSourceRoot() /
        "Samples/StarterArena/Scenes/StarterArena.sagascene";
    const auto temp = std::filesystem::temp_directory_path() / "saga_scene_document_undo.sagascene";
    std::filesystem::copy_file(source, temp, std::filesystem::copy_options::overwrite_existing);
    SagaEditor::SceneDocument document(temp);
    ASSERT_TRUE(document.Load());
    ASSERT_TRUE(document.RenameEntity("door-root", "Entry Door"));
    EXPECT_EQ(document.FindEntity("door-root")->name, "Entry Door");
    ASSERT_TRUE(document.Undo());
    EXPECT_EQ(document.FindEntity("door-root")->name, "DoorRoot");
    std::filesystem::remove(temp);
}

namespace
{
/// Loads a hand-made scene and returns the problem it reports.
std::string SceneProblem(const std::string& name, const std::string& entities)
{
    const auto path = std::filesystem::temp_directory_path() / ("saga_scene_words_" + name + ".sagascene");
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << R"({"schemaVersion":2,"sceneId":"words.scene","entities":[)" << entities << "]}";
    }
    SagaEditor::SceneDocument document(path);
    const bool loaded = document.Load();
    std::filesystem::remove(path);
    if (loaded || document.Diagnostics().empty()) return {};
    return document.Diagnostics().front().message;
}
} // namespace

TEST(SceneDocumentTests, ABrokenSceneFileNamesTheObjectInInspectorWords)
{
    const std::string transform =
        R"({"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]})";
    const std::string light =
        R"({"type":"DirectionalLight","color":[1,1,1],"intensity":1,"castsShadows":true})";

    EXPECT_EQ(SceneProblem("twice", R"({"entityId":"sun","name":"Sun","components":[)" +
                  transform + "," + light + "," + light + "]}"),
              "\"Sun\": has Light twice.");

    const auto camera = SceneProblem("camera",
        R"({"entityId":"cam","name":"MainCamera","components":[{"type":"Camera",)"
        R"("projection":"Perspective","primary":true,"verticalFovDegrees":200,)"
        R"("nearClip":0.1,"farClip":100}]})");
    EXPECT_EQ(camera.rfind("\"MainCamera\": Camera settings are out of range.", 0), 0u) << camera;

    const auto unknown = SceneProblem("unknown",
        R"({"entityId":"ship","name":"Ship","components":[{"type":"Rocket"}]})");
    EXPECT_NE(unknown.find("\"Ship\""), std::string::npos) << unknown;
    EXPECT_NE(unknown.find("\"Rocket\""), std::string::npos) << unknown;
    EXPECT_NE(unknown.find("package"), std::string::npos) << unknown;

    // No engine field names or rule words leak into what the creator reads.
    for (const auto& message : {camera, unknown})
    {
        EXPECT_EQ(message.find("entity"), std::string::npos) << message;
        EXPECT_EQ(message.find("Invalid"), std::string::npos) << message;
    }
}

TEST(SceneDocumentTests, ASceneTurnsTwoDimensionalWithItsCameraAndBackInOneUndo)
{
    const auto source = TestSourceRoot() / "Samples/EmptyProject/Scenes/Main.sagascene";
    const auto temp = std::filesystem::temp_directory_path() / "saga_scene_document_dimension.sagascene";
    std::filesystem::copy_file(source, temp, std::filesystem::copy_options::overwrite_existing);
    SagaEditor::SceneDocument document(temp);
    ASSERT_TRUE(document.Load());
    EXPECT_EQ(document.Dimension(), SagaEditor::SceneDimension::ThreeD);
    const auto camera = [&]
    {
        for (const auto& entity : document.Entities())
            for (const auto& component : entity.components)
                if (component.type == "Camera") return std::make_pair(&entity, component.canonicalProperties);
        return std::make_pair(static_cast<const SagaEditor::SceneEntityReadModel*>(nullptr), std::string{});
    };
    ASSERT_NE(camera().first, nullptr);

    ASSERT_TRUE(document.SetDimension(SagaEditor::SceneDimension::TwoD));
    EXPECT_EQ(document.Dimension(), SagaEditor::SceneDimension::TwoD);
    auto [entity, properties] = camera();
    EXPECT_NE(properties.find("\"Orthographic\""), std::string::npos) << properties;
    EXPECT_NE(properties.find("orthographicSize"), std::string::npos) << properties;
    EXPECT_EQ(properties.find("verticalFovDegrees"), std::string::npos) << properties;
    ASSERT_TRUE(entity->transform.has_value());
    EXPECT_EQ(entity->transform->rotation, (std::array<double, 4>{0, 0, 0, 1})) << "faces the X/Y plane";
    EXPECT_GE(entity->transform->position[2], 1.0) << "in front of the plane";
    EXPECT_FALSE(document.SetDimension(SagaEditor::SceneDimension::TwoD)) << "already 2D";

    ASSERT_TRUE(document.SetDimension(SagaEditor::SceneDimension::ThreeD));
    EXPECT_NE(camera().second.find("\"Perspective\""), std::string::npos);
    ASSERT_TRUE(document.Undo());
    EXPECT_EQ(document.Dimension(), SagaEditor::SceneDimension::TwoD);
    ASSERT_TRUE(document.Undo());
    EXPECT_EQ(document.Dimension(), SagaEditor::SceneDimension::ThreeD);
    EXPECT_NE(camera().second.find("verticalFovDegrees"), std::string::npos);
    std::filesystem::remove(temp);
}

TEST(SceneDocumentTests, TwoDimensionalScenesCheckTheirSettings)
{
    const auto camera = SceneProblem("orthographic",
        R"({"entityId":"cam","name":"MainCamera","components":[{"type":"Camera",)"
        R"("projection":"Orthographic","primary":true,"orthographicSize":0,)"
        R"("nearClip":0.1,"farClip":100}]})");
    EXPECT_EQ(camera.rfind("\"MainCamera\": Camera settings are out of range. Size", 0), 0u) << camera;
    EXPECT_TRUE(SceneProblem("orthographic-ok",
        R"({"entityId":"cam","name":"MainCamera","components":[{"type":"Camera",)"
        R"("projection":"Orthographic","primary":true,"orthographicSize":5,)"
        R"("nearClip":0.1,"farClip":100}]})").empty());

    const auto path = std::filesystem::temp_directory_path() / "saga_scene_dimension_invalid.sagascene";
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << R"({"schemaVersion":2,"sceneId":"flat.scene","dimension":"4D","entities":[]})";
    }
    SagaEditor::SceneDocument document(path);
    EXPECT_FALSE(document.Load());
    ASSERT_FALSE(document.Diagnostics().empty());
    EXPECT_EQ(document.Diagnostics().front().code, "Scene.DimensionInvalid");
    std::filesystem::remove(path);
}
