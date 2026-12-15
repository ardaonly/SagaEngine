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
