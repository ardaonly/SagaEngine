// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "TestSourceRoot.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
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

namespace
{
/// A schema 3 scene: every object has a kind and lives in a place.
class SceneKindsAndPlacesTests : public ::testing::Test
{
protected:
    const std::filesystem::path folder = std::filesystem::temp_directory_path() /
        ("saga-kinds-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const std::filesystem::path file = folder / "Test.sagascene";
    SagaEditor::SceneDocument scene{file};

    static std::string Transform()
    {
        return R"({"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]})";
    }

    void SetUp() override
    {
        std::filesystem::create_directories(folder);
        std::ofstream(file) << R"({"schemaVersion":3,"sceneId":"test","dimension":"3D","entities":[)"
            R"({"entityId":"box","name":"Box","kind":"Part","place":"World","components":[)" + Transform() +
            R"(,{"type":"MeshRenderer","meshAssetId":"m","materialAssetId":"t"}]},)"
            R"({"entityId":"lid","name":"Lid","kind":"Group","place":"World","parentEntityId":"box",)"
            R"("components":[)" + Transform() + R"(]}]})";
        ASSERT_TRUE(scene.Load());
    }

    void TearDown() override
    {
        (void)scene.DiscardRecovery();
        std::filesystem::remove_all(folder);
    }
};
} // namespace

TEST_F(SceneKindsAndPlacesTests, ReadsKindsAndPlaces)
{
    EXPECT_TRUE(scene.HasPlaces());
    EXPECT_EQ(scene.FindEntity("box")->kind, "Part");
    EXPECT_EQ(scene.FindEntity("lid")->place, "World");
}

TEST_F(SceneKindsAndPlacesTests, NewObjectsGetAKindAndTheirParentsPlace)
{
    const auto camera = scene.CreateEntity("Camera", std::nullopt, "[" + Transform() +
        R"(,{"type":"Camera","projection":"Perspective","primary":false,"verticalFovDegrees":60,)"
        R"("nearClip":0.1,"farClip":100}])");
    ASSERT_TRUE(camera);
    EXPECT_EQ(scene.FindEntity(*camera)->kind, "Camera");  // read from its components
    EXPECT_EQ(scene.FindEntity(*camera)->place, "World");

    const auto start = scene.CreateEntity("Start", std::nullopt, "[" + Transform() + "]", "PlayerStart",
                                          "PlayerTemplate");
    ASSERT_TRUE(start);
    EXPECT_EQ(scene.FindEntity(*start)->kind, "PlayerStart");
    EXPECT_EQ(scene.FindEntity(*start)->place, "PlayerTemplate");

    // A child lives where its parent lives, whatever was asked.
    const auto child = scene.CreateEntity("Child", "box", "[" + Transform() + "]", {}, "ServerStorage");
    ASSERT_TRUE(child);
    EXPECT_EQ(scene.FindEntity(*child)->place, "World");

    // A kind needs what makes it one.
    EXPECT_FALSE(scene.CreateEntity("Body", std::nullopt, "[" + Transform() + "]", "PhysicsBody"));
    EXPECT_FALSE(scene.CreateEntity("Odd", std::nullopt, "[" + Transform() + "]", "Spaceship"));

    const auto tree = scene.CreateEntityTree(std::nullopt,
        R"([{"name":"Hero","kind":"Character","components":[)" + Transform() +
        R"(,{"type":"Collider","shape":"Capsule","size":[1,1,1],"center":[0,0,0],"friction":0,)"
        R"("restitution":0,"isTrigger":false,"layer":0}]},{"name":"Hat","parent":0,"components":[)" +
        Transform() + "]}]");
    ASSERT_TRUE(tree);
    EXPECT_EQ(scene.FindEntity(*tree)->kind, "Character");
}

TEST_F(SceneKindsAndPlacesTests, PlacesMoveWholeObjectsAndParentsKeepThemTogether)
{
    ASSERT_TRUE(scene.SetPlace("box", "ServerStorage"));
    EXPECT_EQ(scene.FindEntity("box")->place, "ServerStorage");
    EXPECT_EQ(scene.FindEntity("lid")->place, "ServerStorage");
    EXPECT_FALSE(scene.SetPlace("box", "Attic"));

    // Taken out of the box, the lid leaves storage for the world.
    ASSERT_TRUE(scene.SetPlace("lid", "World"));
    EXPECT_FALSE(scene.FindEntity("lid")->parentEntityId.has_value());
    EXPECT_EQ(scene.FindEntity("box")->place, "ServerStorage");

    // Put back under the box, it lives where the box lives.
    ASSERT_TRUE(scene.SetParent("lid", "box"));
    EXPECT_EQ(scene.FindEntity("lid")->place, "ServerStorage");
    ASSERT_TRUE(scene.Undo());
    EXPECT_EQ(scene.FindEntity("lid")->place, "World");
}

TEST_F(SceneKindsAndPlacesTests, AKindKeepsWhatMakesItThatKind)
{
    EXPECT_FALSE(scene.RemoveComponent("box", "MeshRenderer"));
    ASSERT_TRUE(scene.SetKind("box", "PhysicsBody"));
    const auto* box = scene.FindEntity("box");
    EXPECT_EQ(box->kind, "PhysicsBody");
    const auto has = [box](std::string_view type)
    {
        return std::any_of(box->components.begin(), box->components.end(),
            [type](const auto& component) { return component.type == type; });
    };
    EXPECT_TRUE(has("RigidBody"));
    EXPECT_TRUE(has("Collider"));
    EXPECT_TRUE(has("MeshRenderer"));
    ASSERT_TRUE(scene.SetKind("box", "Group"));
    EXPECT_TRUE(scene.RemoveComponent("box", "RigidBody"));  // a group needs none of it
}

TEST_F(SceneKindsAndPlacesTests, ADimensionStaysWrittenFromSchemaThree)
{
    ASSERT_TRUE(scene.SetDimension(SagaEditor::SceneDimension::TwoD));
    ASSERT_TRUE(scene.SetDimension(SagaEditor::SceneDimension::ThreeD));
    EXPECT_NE(scene.Snapshot().inMemoryRevision, 0U);
    EXPECT_EQ(scene.Dimension(), SagaEditor::SceneDimension::ThreeD);
    // The file keeps saying 3D, which schema 3 requires.
    EXPECT_TRUE(scene.Diagnostics().empty());
}

TEST_F(SceneKindsAndPlacesTests, AnOlderSceneMovesUpWhenAnObjectChangesPlace)
{
    std::ofstream(file) << R"({"schemaVersion":1,"sceneId":"test","entities":[)"
        R"({"entityId":"box","name":"Box","components":[)" + Transform() +
        R"(,{"type":"MeshRenderer","meshAssetId":"m","materialAssetId":"t"}]},)"
        R"({"entityId":"spawn","name":"Spawn","components":[)" + Transform() + R"(]}]})";
    SagaEditor::SceneDocument older(file);
    ASSERT_TRUE(older.Load());
    EXPECT_FALSE(older.HasPlaces());
    EXPECT_EQ(older.FindEntity("box")->kind, "Part");
    EXPECT_EQ(older.FindEntity("spawn")->kind, "PlayerStart");

    ASSERT_TRUE(older.SetPlace("box", "ServerStorage"));
    EXPECT_TRUE(older.HasPlaces());
    EXPECT_TRUE(older.Diagnostics().empty());
    EXPECT_EQ(older.FindEntity("box")->place, "ServerStorage");
    EXPECT_EQ(older.FindEntity("spawn")->place, "World");
    EXPECT_EQ(older.FindEntity("spawn")->kind, "PlayerStart");
    EXPECT_EQ(older.Dimension(), SagaEditor::SceneDimension::ThreeD);
}

TEST(SceneDocumentKindTests, OlderScenesReadTheirKindFromTheirComponents)
{
    const auto path = TestSourceRoot() / "Samples/StarterArena/Scenes/StarterArena.sagascene";
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    EXPECT_EQ(document.FindEntity("player-start")->kind, "PlayerStart");
    EXPECT_EQ(document.FindEntity("starter-arena")->kind, "Group");
}

TEST(SceneDocumentTests, TwoDimensionalCollidersTakeOutlinesAndTurnBackIntoBoxesIn3D)
{
    const auto path = std::filesystem::temp_directory_path() / ("saga_scene_collider_2d_" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".sagascene");
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << R"({"schemaVersion":2,"sceneId":"flat.scene","dimension":"2D","entities":[)"
                R"({"entityId":"ledge","name":"Ledge","components":[{"type":"Transform",)"
                R"("position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]},{"type":"Collider",)"
                R"("shape":"Box","size":[4,1,1],"center":[0,0,0],"friction":0.5,"restitution":0,)"
                R"("isTrigger":false,"layer":0}]}]})";
    }
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    const auto collider = [&]
    {
        const auto* entity = document.FindEntity("ledge");
        const auto found = std::find_if(entity->components.begin(), entity->components.end(),
            [](const auto& component) { return component.type == "Collider"; });
        return nlohmann::json::parse(found->canonicalProperties);
    };

    // A box that turns into a polygon starts from its four corners.
    ASSERT_TRUE(document.SetComponentProperty("ledge", "Collider", "shape", "\"Polygon\""));
    auto now = collider();
    ASSERT_EQ(now["points"].size(), 4u);
    EXPECT_DOUBLE_EQ(now["points"][1][0].get<double>(), 2.0);
    EXPECT_DOUBLE_EQ(now["points"][1][1].get<double>(), -0.5);
    // Too few corners is refused; a one-way platform is fine in 2D.
    EXPECT_FALSE(document.SetComponentProperty("ledge", "Collider", "points", "[[0,0],[1,0]]"));
    ASSERT_TRUE(document.SetComponentProperty("ledge", "Collider", "oneWay", "true"));
    ASSERT_TRUE(document.SetComponentProperty("ledge", "Collider", "shape", "\"Box\""));
    EXPECT_FALSE(collider().contains("points"));
    // An edge starts as the line along the box's top.
    ASSERT_TRUE(document.SetComponentProperty("ledge", "Collider", "shape", "\"Edge\""));
    now = collider();
    ASSERT_EQ(now["points"].size(), 2u);
    EXPECT_DOUBLE_EQ(now["points"][0][1].get<double>(), 0.5);

    // In 3D the outline goes and the collider keeps its size as a box.
    ASSERT_TRUE(document.SetDimension(SagaEditor::SceneDimension::ThreeD));
    now = collider();
    EXPECT_EQ(now["shape"], "Box");
    EXPECT_FALSE(now.contains("points"));
    EXPECT_FALSE(now.contains("oneWay"));
    (void)document.DiscardRecovery();
    std::filesystem::remove(path);
}

TEST(SceneDocumentTests, SceneFadeTakesSecondsAndAColor)
{
    const auto path = std::filesystem::temp_directory_path() / ("saga_scene_fade_" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".sagascene");
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << R"({"schemaVersion":2,"sceneId":"level.scene","dimension":"2D","entities":[)"
                R"({"entityId":"door","name":"Door","components":[{"type":"Transform",)"
                R"("position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]},{"type":"SceneFade",)"
                R"("fadeOut":0.35,"fadeIn":0.35,"color":[0,0,0]}]}]})";
    }
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    // From no fade to five seconds, and a color with each part from 0 to 1.
    EXPECT_TRUE(document.SetComponentProperty("door", "SceneFade", "fadeOut", "1"));
    EXPECT_TRUE(document.SetComponentProperty("door", "SceneFade", "fadeIn", "0"));
    EXPECT_FALSE(document.SetComponentProperty("door", "SceneFade", "fadeOut", "9"));
    EXPECT_FALSE(document.SetComponentProperty("door", "SceneFade", "color", "[2,0,0]"));
    EXPECT_TRUE(document.SetComponentProperty("door", "SceneFade", "color", "[1,1,1]"));
    std::filesystem::remove(path);
}

TEST(SceneDocumentTests, TopDownAnimationEventsAndGravityAreChecked)
{
    const auto path = std::filesystem::temp_directory_path() / ("saga_top_down_" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".sagascene");
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << R"({"schemaVersion":2,"sceneId":"level.scene","dimension":"2D","entities":[)"
                R"({"entityId":"hero","name":"Hero","components":[{"type":"Transform",)"
                R"("position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]},)"
                R"({"type":"Sprite","spriteAssetId":"hero","color":[1,1,1,1],"flipX":false,"flipY":false,)"
                R"("layer":"Middle","order":0},)"
                R"({"type":"SpriteAnimation","playing":"walk","followMotion":true,"faceMovement":true,)"
                R"("clips":[{"name":"walk","frames":["hero-1","hero-2"],"framesPerSecond":8,"loop":true}]},)"
                R"({"type":"Gravity2D","gravity":[0,0]}]}]})";
    }
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    EXPECT_TRUE(document.SetComponentProperty("hero", "Sprite", "sortByY", "true"));
    EXPECT_FALSE(document.SetComponentProperty("hero", "Sprite", "sortByY", "2"));
    EXPECT_TRUE(document.SetComponentProperty("hero", "SpriteAnimation", "view", "\"TopDown\""));
    EXPECT_FALSE(document.SetComponentProperty("hero", "SpriteAnimation", "view", "\"Isometric\""));
    // An event is on one of the clip's frames, counted from 1.
    EXPECT_TRUE(document.SetComponentProperty("hero", "SpriteAnimation", "clips",
        R"([{"name":"walk","frames":["hero-1","hero-2"],"framesPerSecond":8,"loop":true,)"
        R"("events":[{"frame":2,"name":"step"}]}])"));
    EXPECT_FALSE(document.SetComponentProperty("hero", "SpriteAnimation", "clips",
        R"([{"name":"walk","frames":["hero-1","hero-2"],"framesPerSecond":8,"loop":true,)"
        R"("events":[{"frame":3,"name":"step"}]}])"));
    EXPECT_TRUE(document.SetComponentProperty("hero", "Gravity2D", "gravity", "[0,-20]"));
    EXPECT_FALSE(document.SetComponentProperty("hero", "Gravity2D", "gravity", "[0,-5000]"));
    std::filesystem::remove(path);
}

TEST(SceneDocumentTests, TwoDimensionalJointsAreChecked)
{
    const auto path = std::filesystem::temp_directory_path() / ("saga_joints_" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".sagascene");
    const auto write = [&path](std::string_view dimension, std::string_view joint)
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << R"({"schemaVersion":2,"sceneId":"level.scene","dimension":")" << dimension << R"(","entities":[)"
                R"({"entityId":"beam","name":"Beam","components":[{"type":"Transform",)"
                R"("position":[0,3,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]},)"
                R"({"entityId":"sign","name":"Sign","components":[{"type":"Transform",)"
                R"("position":[0,2,0],"rotation":[0,0,0,1],"scale":[1,1,1]},)"
             << joint << R"(]}]})";
    };
    constexpr std::string_view hinge =
        R"({"type":"Joint2D","joint":"Hinge","connectedEntityId":"beam","anchor":[0,0.5],"limit":[-1,1]},)"
        R"({"type":"Joint2D","joint":"Distance","connectedEntityId":"","anchor":[0,0],"connectedAnchor":[0,2]})";
    write("2D", hinge);
    {
        SagaEditor::SceneDocument document(path);
        ASSERT_TRUE(document.Load()) << "an object may have more than one joint";
        EXPECT_TRUE(document.SetComponentProperty("sign", "Joint2D", "motor", "[2,100]"));
        EXPECT_FALSE(document.SetComponentProperty("sign", "Joint2D", "limit", "[1,-1]"));
        EXPECT_FALSE(document.SetComponentProperty("sign", "Joint2D", "axis", "[0,1]")) << "a hinge has no axis";
        EXPECT_FALSE(document.SetComponentProperty("sign", "Joint2D", "connectedEntityId", "\"sign\""));
        EXPECT_FALSE(document.SetComponentProperty("sign", "Joint2D", "connectedEntityId", "\"nowhere\""));
        EXPECT_FALSE(document.SetComponentProperty("sign", "Joint2D", "joint", "\"Rope\""));
        EXPECT_TRUE(document.SetComponentProperty("sign", "Joint2D", "breakForce", "400"));
    }
    write("3D", hinge);
    {
        SagaEditor::SceneDocument document(path);
        EXPECT_FALSE(document.Load()) << "joints are for 2D scenes";
    }
    std::filesystem::remove(path);
}
