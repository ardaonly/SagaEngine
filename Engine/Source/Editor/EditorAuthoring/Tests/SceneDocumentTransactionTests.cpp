// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>

TEST(SceneDocumentTransactionTests, MutationFlowsThroughSharedUndoJournal)
{
    const auto path = std::filesystem::temp_directory_path() /
        ("saga-scene-transaction-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    std::ofstream(path) <<
        R"({"schemaVersion":1,"sceneId":"main","entities":[{"entityId":"root","name":"Before","components":[{"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]}]})";
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    SagaEditor::UndoRedoStack journal;
    SagaEditor::SceneDocumentTransaction transaction(document, journal);

    ASSERT_TRUE(transaction.RenameEntity("root", "After"));
    EXPECT_EQ(document.FindEntity("root")->name, "After");
    EXPECT_EQ(journal.GetUndoLabel(), "Rename Entity");
    journal.Undo();
    EXPECT_EQ(document.FindEntity("root")->name, "Before");
    journal.Redo();
    EXPECT_EQ(document.FindEntity("root")->name, "After");
    std::filesystem::remove(path);
}

TEST(SceneDocumentTransactionTests, InvalidMutationNeverEntersJournal)
{
    const auto path = std::filesystem::temp_directory_path() /
        ("saga-scene-invalid-transaction-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    std::ofstream(path) << R"({"schemaVersion":1,"sceneId":"main","entities":[]})";
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    SagaEditor::UndoRedoStack journal;
    SagaEditor::SceneDocumentTransaction transaction(document, journal);

    EXPECT_FALSE(transaction.RenameEntity("missing", "Nope"));
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_FALSE(document.Snapshot().dirty);
    std::filesystem::remove(path);
}

namespace
{
std::filesystem::path WriteScene(const char* tag, const char* text)
{
    const auto path = std::filesystem::temp_directory_path() /
        (std::string("saga-scene-") + tag + "-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    std::ofstream(path) << text;
    return path;
}

constexpr const char* HierarchyScene = R"({"schemaVersion":2,"sceneId":"main","entities":[
  {"entityId":"door","name":"Door","components":[
    {"type":"Transform","position":[1,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]},
    {"type":"BehaviorAttachment","attachmentId":"door-behavior","behaviorModuleId":"behavior://door",
     "instanceConfiguration":{},"requiredCapabilities":[],"enabled":true}]},
  {"entityId":"handle","name":"Handle","parentEntityId":"door","components":[
    {"type":"Transform","position":[0,1,0],"rotation":[0,0,0,1],"scale":[1,1,1]},
    {"type":"TriggerVolume","bounds":[1,1,1],"enabled":true,"acceptedCategory":"player"},
    {"type":"ScriptEventBinding","eventType":"TriggerEnter","sourceEntityId":"handle",
     "targetEntityId":"door","behaviorModuleId":"behavior://door",
     "targetAttachmentId":"door-behavior","namedActionId":"Open"}]},
  {"entityId":"lamp","name":"Lamp","components":[]}]})";
}

TEST(SceneDocumentTransactionTests, CreateDeleteAreSingleUndoableSteps)
{
    const auto path = WriteScene("create", R"({"schemaVersion":2,"sceneId":"main","entities":[]})");
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    SagaEditor::UndoRedoStack journal;
    SagaEditor::SceneDocumentTransaction transaction(document, journal);

    const auto cube = transaction.CreateEntity("Red Cube", std::nullopt,
        R"([{"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}])");
    ASSERT_TRUE(cube.has_value());
    EXPECT_EQ(*cube, "red-cube");
    const auto second = transaction.CreateEntity("Red Cube", cube, "[]");
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(*second, "red-cube-2") << "ids stay unique when names repeat";
    EXPECT_EQ(document.FindEntity(*second)->parentEntityId, cube);

    ASSERT_TRUE(transaction.DeleteEntities({*cube}));
    EXPECT_TRUE(document.Entities().empty()) << "deleting a parent takes its children";
    EXPECT_EQ(journal.GetUndoLabel(), "Delete Entity");
    journal.Undo();
    EXPECT_EQ(document.Entities().size(), 2U);
    journal.Undo();
    journal.Undo();
    EXPECT_TRUE(document.Entities().empty());
    journal.Redo();
    EXPECT_NE(document.FindEntity("red-cube"), nullptr);

    EXPECT_FALSE(transaction.CreateEntity("Bad", std::nullopt, R"([{"type":"Nope"}])").has_value());
    EXPECT_EQ(journal.GetUndoLabel(), "Create Entity") << "a refused change leaves no step";
    std::filesystem::remove(path);
}

TEST(SceneDocumentTransactionTests, DeletingAReferencedEntityIsRefused)
{
    const auto path = WriteScene("referenced", HierarchyScene);
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    SagaEditor::UndoRedoStack journal;
    SagaEditor::SceneDocumentTransaction transaction(document, journal);

    // The door is the handle's event target, but the handle goes with it.
    ASSERT_TRUE(transaction.DeleteEntities({"door"}));
    EXPECT_EQ(document.Entities().size(), 1U);
    journal.Undo();
    ASSERT_TRUE(transaction.SetParent("handle", std::nullopt));
    EXPECT_FALSE(transaction.DeleteEntities({"door"}))
        << "the handle now outlives the door and still points at it";
    EXPECT_NE(document.FindEntity("door"), nullptr);
    std::filesystem::remove(path);
}

TEST(SceneDocumentTransactionTests, DuplicateCopiesTheSubtreeWithFreshIdentities)
{
    const auto path = WriteScene("duplicate", HierarchyScene);
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    SagaEditor::UndoRedoStack journal;
    SagaEditor::SceneDocumentTransaction transaction(document, journal);

    const auto copy = transaction.DuplicateEntity("door");
    ASSERT_TRUE(copy.has_value());
    EXPECT_EQ(*copy, "door-2");
    const auto& entities = document.Entities();
    ASSERT_EQ(entities.size(), 5U);
    EXPECT_EQ(entities[2].entityId, "door-2") << "the copy sits right after the original subtree";
    EXPECT_EQ(entities[2].name, "Door (1)");
    EXPECT_EQ(entities[3].entityId, "handle-2");
    EXPECT_EQ(entities[3].name, "Handle");
    EXPECT_EQ(entities[3].parentEntityId, std::optional<std::string>("door-2"));
    const auto& binding = entities[3].components[2].canonicalProperties;
    EXPECT_NE(binding.find("\"targetEntityId\":\"door-2\""), std::string::npos) << binding;
    EXPECT_NE(binding.find("\"sourceEntityId\":\"handle-2\""), std::string::npos) << binding;
    EXPECT_NE(binding.find("\"targetAttachmentId\":\"door-behavior-2\""), std::string::npos) << binding;

    const auto again = transaction.DuplicateEntity("door-2");
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(document.FindEntity(*again)->name, "Door (2)");
    journal.Undo();
    journal.Undo();
    EXPECT_EQ(document.Entities().size(), 3U);
    std::filesystem::remove(path);
}

TEST(SceneDocumentTransactionTests, ReparentRefusesCyclesAndUndoes)
{
    const auto path = WriteScene("reparent", HierarchyScene);
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    SagaEditor::UndoRedoStack journal;
    SagaEditor::SceneDocumentTransaction transaction(document, journal);

    ASSERT_TRUE(transaction.SetParent("lamp", std::string("handle")));
    EXPECT_EQ(document.FindEntity("lamp")->parentEntityId, std::optional<std::string>("handle"));
    EXPECT_FALSE(transaction.SetParent("door", std::string("lamp"))) << "door > handle > lamp > door";
    EXPECT_FALSE(transaction.SetParent("door", std::string("door")));
    EXPECT_EQ(journal.GetUndoLabel(), "Change Parent");
    journal.Undo();
    EXPECT_FALSE(document.FindEntity("lamp")->parentEntityId.has_value());
    std::filesystem::remove(path);
}

TEST(SceneDocumentTransactionTests, RotationReadsAndWritesAsEulerDegrees)
{
    const auto identity = SagaEditor::RotationToEulerDegrees({0.0, 0.0, 0.0, 1.0});
    EXPECT_EQ(identity, (std::array<double, 3>{0.0, 0.0, 0.0}));
    const auto quarterYaw = SagaEditor::EulerDegreesToRotation({0.0, 90.0, 0.0});
    EXPECT_NEAR(quarterYaw[1], std::sqrt(0.5), 1.0e-6);
    EXPECT_NEAR(quarterYaw[3], std::sqrt(0.5), 1.0e-6);
    const std::array<double, 3> angles{30.0, -45.0, 120.0};
    const auto back = SagaEditor::RotationToEulerDegrees(SagaEditor::EulerDegreesToRotation(angles));
    for (std::size_t axis = 0; axis < 3; ++axis) EXPECT_NEAR(back[axis], angles[axis], 0.01);
}

TEST(SceneDocumentTransactionTests, DragBecomesOneUndoStep)
{
    const auto path = std::filesystem::temp_directory_path() /
        ("saga-scene-drag-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    std::ofstream(path) <<
        R"({"schemaVersion":1,"sceneId":"main","entities":[{"entityId":"box","name":"Box","components":[{"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]}]})";
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    SagaEditor::UndoRedoStack journal;
    {
        SagaEditor::SceneTransformDrag drag(document, journal, "box");
        for (const double x : {0.5, 1.0, 1.5})
        {
            SagaEditor::SceneTransformReadModel transform;
            transform.position = {x, 0.0, 0.0};
            ASSERT_TRUE(drag.Update(transform));
            EXPECT_DOUBLE_EQ(document.FindEntity("box")->transform->position[0], x);
        }
        EXPECT_TRUE(drag.Commit());
    }
    EXPECT_DOUBLE_EQ(document.FindEntity("box")->transform->position[0], 1.5);
    EXPECT_EQ(journal.GetUndoLabel(), "Edit Transform");
    journal.Undo();
    EXPECT_DOUBLE_EQ(document.FindEntity("box")->transform->position[0], 0.0);
    EXPECT_FALSE(journal.CanUndo()) << "the whole drag was a single step";
    {
        SagaEditor::SceneTransformDrag abandoned(document, journal, "box");
        SagaEditor::SceneTransformReadModel transform;
        transform.position = {4.0, 0.0, 0.0};
        ASSERT_TRUE(abandoned.Update(transform));
    }
    EXPECT_DOUBLE_EQ(document.FindEntity("box")->transform->position[0], 0.0)
        << "a drag that never ends cleanly puts the entity back";
    std::filesystem::remove(path);
}

TEST(SceneDocumentTransactionTests, EveryReadyMadeObjectIsAValidSceneEntity)
{
    const auto path = std::filesystem::temp_directory_path() /
        ("saga-scene-presets-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    std::ofstream(path) << R"({"schemaVersion":1,"sceneId":"main","entities":[]})";
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    SagaEditor::UndoRedoStack journal;
    SagaEditor::SceneDocumentTransaction transaction(document, journal);
    ASSERT_FALSE(SagaEditor::BuiltinSceneObjectPresets().empty());
    for (const auto& preset : SagaEditor::BuiltinSceneObjectPresets())
    {
        const auto created = transaction.CreateEntity(preset.displayName, std::nullopt, preset.componentsJson);
        ASSERT_TRUE(created.has_value()) << preset.id;
        const auto* entity = document.FindEntity(*created);
        ASSERT_NE(entity, nullptr);
        EXPECT_TRUE(entity->transform.has_value()) << preset.id;
        EXPECT_EQ(entity->name, preset.displayName);
    }
    EXPECT_NE(SagaEditor::FindSceneObjectPreset("camera"), nullptr);
    EXPECT_EQ(SagaEditor::FindSceneObjectPreset("nope"), nullptr);
    std::filesystem::remove(path);
}

TEST(SceneDocumentTransactionTests, ComponentsAreAddedEditedAndRemovedAsUndoableSteps)
{
    const auto path = std::filesystem::temp_directory_path() /
        ("saga-scene-components-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    std::ofstream(path) << R"({"schemaVersion":1,"sceneId":"main","entities":[]})";
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    SagaEditor::UndoRedoStack journal;
    SagaEditor::SceneDocumentTransaction transaction(document, journal);
    const auto id = transaction.CreateEntity("Thing", std::nullopt, "[]");
    ASSERT_TRUE(id.has_value());
    const auto componentCount = [&] { return document.FindEntity(*id)->components.size(); };
    const auto before = componentCount();

    for (const auto& preset : SagaEditor::BuiltinComponentPresets())
    {
        ASSERT_TRUE(transaction.AddComponent(*id, preset.componentJson)) << preset.type;
        // One component of each type.
        EXPECT_FALSE(transaction.AddComponent(*id, preset.componentJson)) << preset.type;
    }
    EXPECT_EQ(componentCount(), before + SagaEditor::BuiltinComponentPresets().size());

    ASSERT_TRUE(transaction.SetComponentProperty(*id, "DirectionalLight", "intensity", "2.5"));
    const auto* entity = document.FindEntity(*id);
    const auto light = std::find_if(entity->components.begin(), entity->components.end(),
        [](const auto& component) { return component.type == "DirectionalLight"; });
    ASSERT_NE(light, entity->components.end());
    EXPECT_NE(light->canonicalProperties.find("2.5"), std::string::npos);
    // Same value again changes nothing; the type itself cannot be edited.
    EXPECT_FALSE(transaction.SetComponentProperty(*id, "DirectionalLight", "intensity", "2.5"));
    EXPECT_FALSE(transaction.SetComponentProperty(*id, "DirectionalLight", "type", "\"Camera\""));
    // The scene refuses a camera projection it does not support.
    EXPECT_FALSE(transaction.SetComponentProperty(*id, "Camera", "projection", "\"Fisheye\""));

    ASSERT_TRUE(transaction.RemoveComponent(*id, "Camera"));
    EXPECT_FALSE(transaction.RemoveComponent(*id, "Transform"));
    EXPECT_EQ(componentCount(), before + SagaEditor::BuiltinComponentPresets().size() - 1);

    journal.Undo(); // remove
    EXPECT_EQ(componentCount(), before + SagaEditor::BuiltinComponentPresets().size());
    journal.Undo(); // property
    entity = document.FindEntity(*id);
    const auto restored = std::find_if(entity->components.begin(), entity->components.end(),
        [](const auto& component) { return component.type == "DirectionalLight"; });
    EXPECT_EQ(restored->canonicalProperties.find("2.5"), std::string::npos);
    std::filesystem::remove(path);
}
