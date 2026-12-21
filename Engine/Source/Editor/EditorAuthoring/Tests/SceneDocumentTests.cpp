// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "TestSourceRoot.h"

#include <gtest/gtest.h>

#include <chrono>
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

namespace
{
class SceneTreeAppendTests : public ::testing::Test
{
protected:
    const std::filesystem::path folder = std::filesystem::temp_directory_path() /
        ("saga-tree-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const std::filesystem::path file = folder / "Test.sagascene";
    SagaEditor::SceneDocument scene{file};

    void SetUp() override
    {
        std::filesystem::create_directories(folder);
        std::ofstream(file) << R"({"schemaVersion":2,"sceneId":"test","dimension":"2D","entities":[)"
            R"({"entityId":"a","name":"Original","components":[{"type":"Transform",)"
            R"("position":[1,2,3],"rotation":[0,0,0,1],"scale":[1,1,1]}]}]})";
        ASSERT_TRUE(scene.Load());
    }

    void TearDown() override
    {
        (void)scene.DiscardRecovery();
        std::filesystem::remove_all(folder);
    }
};

TEST_F(SceneTreeAppendTests, RejectedSuffixLeavesNoRowsIdsHistoryOrNotifications)
{
    const auto revision = scene.Snapshot().inMemoryRevision;
    int changes = 0;
    const auto subscription = scene.SubscribeChanges([&] { ++changes; });
    EXPECT_FALSE(scene.CreateEntityTree("a", R"([{"name":"A","components":[]},
        {"name":"Bad","parent":0,"components":[{"type":"Transform","position":[0]}]}])"));
    ASSERT_FALSE(scene.Diagnostics().empty());
    EXPECT_EQ(scene.Diagnostics().front().code, "Scene.TransformInvalid");
    EXPECT_FALSE(scene.CreateEntityTree("a", R"([{"name":"A","components":[]},
        {"name":"Bad","parent":1,"components":[]}])"));
    EXPECT_EQ(scene.Snapshot().inMemoryRevision, revision);
    EXPECT_FALSE(scene.Snapshot().dirty);
    EXPECT_FALSE(scene.CanUndo());
    EXPECT_EQ(changes, 0);
    EXPECT_EQ(scene.Entities().size(), 1u);
    EXPECT_FALSE(scene.FindEntity("a-2"));

    const auto group = scene.CreateEntityTree("a", R"([{"name":"A","components":[]}])");
    ASSERT_TRUE(group);
    EXPECT_EQ(*group, "a-2");
    EXPECT_EQ(changes, 1);
    scene.UnsubscribeChanges(subscription);
    ASSERT_TRUE(scene.Undo());
    EXPECT_FALSE(scene.CanUndo());
    EXPECT_FALSE(scene.Snapshot().dirty);
    EXPECT_EQ(scene.Entities().size(), 1u);
}

TEST_F(SceneTreeAppendTests, ReallocationReindexesBothOldAndNewIdsBeforeNotifying)
{
    std::size_t changes = 0;
    const auto subscription = scene.SubscribeChanges([&]
    {
        ++changes;
        for (const auto& entity : scene.Entities())
            EXPECT_EQ(scene.FindEntity(entity.entityId), &entity);
    });
    ASSERT_TRUE(scene.FindEntity("a"));
    ASSERT_FALSE(scene.FindEntity("a")->components.empty());
    const auto original = scene.FindEntity("a")->components.front().canonicalProperties;
    std::string tree = R"([{"name":"Group","components":[]})";
    for (int i = 0; i < 1024; ++i)
        tree += R"(,{"name":"Oak )" + std::to_string(i) + R"(","parent":0,"components":[]})";
    tree += "]";
    ASSERT_TRUE(scene.CreateEntityTree("a", tree));
    ASSERT_TRUE(scene.CreateEntityTree("a", tree));
    EXPECT_EQ(changes, 2u);
    EXPECT_EQ(scene.Entities().size(), 2051u);
    ASSERT_TRUE(scene.FindEntity("oak-1023-2"));
    EXPECT_EQ(scene.FindEntity("oak-1023-2")->parentEntityId, "group-2");
    ASSERT_TRUE(scene.Undo());
    EXPECT_FALSE(scene.FindEntity("group-2"));
    EXPECT_TRUE(scene.FindEntity("oak-1023"));
    ASSERT_TRUE(scene.Redo());
    EXPECT_EQ(changes, 4u);
    scene.UnsubscribeChanges(subscription);
    ASSERT_EQ(scene.Save(), SagaEditor::DocumentSaveStatus::Saved);
    SagaEditor::SceneDocument reopened(file);
    ASSERT_TRUE(reopened.Load());
    EXPECT_EQ(reopened.Dimension(), SagaEditor::SceneDimension::TwoD);
    ASSERT_EQ(reopened.Entities().size(), scene.Entities().size());
    ASSERT_TRUE(reopened.FindEntity("a"));
    EXPECT_EQ(reopened.FindEntity("a")->components.front().canonicalProperties, original);
    for (const auto& entity : scene.Entities())
    {
        const auto* saved = reopened.FindEntity(entity.entityId);
        ASSERT_TRUE(saved);
        EXPECT_EQ(saved->parentEntityId, entity.parentEntityId);
    }
}

TEST_F(SceneTreeAppendTests, ObserverCanStartAnotherEditAfterTheAppend)
{
    int callbacks = 0;
    const auto subscription = scene.SubscribeChanges([&]
    {
        if (++callbacks == 1)
        {
            ASSERT_TRUE(scene.FindEntity("oak"));
            EXPECT_TRUE(scene.RenameEntity("oak", "Pine"));
        }
    });
    ASSERT_TRUE(scene.CreateEntityTree("a", R"([{"name":"Oak","components":[]}])"));
    scene.UnsubscribeChanges(subscription);
    EXPECT_EQ(callbacks, 2);
    ASSERT_TRUE(scene.FindEntity("oak"));
    EXPECT_EQ(scene.FindEntity("oak")->name, "Pine");
    ASSERT_TRUE(scene.Undo());
    EXPECT_EQ(scene.FindEntity("oak")->name, "Oak");
    ASSERT_TRUE(scene.Undo());
    EXPECT_FALSE(scene.FindEntity("oak"));
}
}
