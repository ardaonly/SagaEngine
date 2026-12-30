// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/SceneEditing/GameplayPieces.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/Scripting/NewBehavior.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"
#include "SagaEditor/Viewport/ViewportCamera.h"
#include "TestSourceRoot.h"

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

TEST(SceneDocumentTransactionTests, CreateFlatCameraUndoRedoAndReopen)
{
    using namespace SagaEditor;
    const auto path = WriteScene("frame-flat",
        R"({"schemaVersion":3,"sceneId":"flat","dimension":"2D","entities":[]})");
    SceneDocument scene(path);
    ASSERT_TRUE(scene.Load());
    UndoRedoStack journal;
    SceneDocumentTransaction edit(scene, journal);
    ViewportCamera view;
    EXPECT_EQ(edit.SetCameraFromView(view), CameraFrameResult::InvalidView);
    EXPECT_FALSE(journal.CanUndo());
    view.SnapToAxis(AxisSnap::Front);
    view.pivot = {3, -2, 0};
    view.orbitRadius = 10.0f;
    view.orthoHalfHeight = 1.95f;
    ASSERT_EQ(edit.SetCameraFromView(view), CameraFrameResult::Created);
    ASSERT_EQ(scene.Entities().size(), 1u);
    EXPECT_EQ(scene.Entities().front().kind, "Camera");
    EXPECT_EQ(scene.Entities().front().place, "World");
    EXPECT_EQ(edit.SetCameraFromView(view), CameraFrameResult::Unchanged);
    journal.Undo();
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_TRUE(scene.Entities().empty());
    journal.Redo();
    ASSERT_EQ(scene.Save(), DocumentSaveStatus::Saved);
    SceneDocument reopened(path);
    ASSERT_TRUE(reopened.Load());
    const auto shot = BuildEditorRenderSceneSnapshot(reopened);
    ASSERT_TRUE(shot.snapshot.gameCamera);
    EXPECT_FLOAT_EQ(shot.snapshot.gameCamera->orthographicSize, view.orthoHalfHeight);
    EXPECT_EQ(shot.snapshot.gameCamera->worldTransform.position, view.GetPosition());
    std::filesystem::remove(path);
}

TEST(SceneDocumentTransactionTests, FramingAChildCameraChangesPoseAndLensInOneStep)
{
    using namespace SagaEditor;
    SceneDocument scene(TestSourceRoot() / "Samples/StarterArena/Scenes/StarterArena.sagascene");
    ASSERT_TRUE(scene.Load());
    SceneTransformReadModel rig;
    rig.rotation = EulerDegreesToRotation({12, 37, -6});
    rig.position = {2, -1, 4};
    rig.scale = {2, 0.75, 1.25};
    ASSERT_TRUE(scene.SetTransform("starter-arena", rig));
    const auto before = BuildEditorRenderSceneSnapshot(scene);
    ASSERT_TRUE(before.snapshot.gameCamera);
    UndoRedoStack journal;
    SceneDocumentTransaction edit(scene, journal);
    ViewportCamera view;
    view.pivot = {-3, 4, 5};
    view.yawRadians = -0.62;
    view.pitchRadians = 0.21;
    view.fovYRadians = 0.8f;
    ASSERT_EQ(edit.SetCameraFromView(view), CameraFrameResult::Updated);
    const auto after = BuildEditorRenderSceneSnapshot(scene);
    ASSERT_TRUE(after.snapshot.gameCamera);
    const auto& shot = *after.snapshot.gameCamera;
    EXPECT_LT((shot.worldTransform.position - view.GetPosition()).Length(), 0.0001f);
    EXPECT_LT((shot.worldTransform.rotation.Rotate({0, 0, -1}) - view.GetForward()).Length(), 0.0001f);
    EXPECT_LT((shot.worldTransform.rotation.Rotate({0, 1, 0}) - view.GetUp()).Length(), 0.0001f);
    EXPECT_NEAR(shot.verticalFovDegrees, 45.836624f, 0.0001f);
    EXPECT_FLOAT_EQ(shot.nearClip, before.snapshot.gameCamera->nearClip);
    EXPECT_FLOAT_EQ(shot.farClip, before.snapshot.gameCamera->farClip);
    EXPECT_EQ(edit.SetCameraFromView(view), CameraFrameResult::Unchanged);
    journal.Undo();
    EXPECT_FALSE(journal.CanUndo());
    const auto restored = BuildEditorRenderSceneSnapshot(scene);
    ASSERT_TRUE(restored.snapshot.gameCamera);
    EXPECT_EQ(restored.snapshot.gameCamera->worldTransform, before.snapshot.gameCamera->worldTransform);
    EXPECT_EQ(restored.snapshot.gameCamera->verticalFovDegrees, before.snapshot.gameCamera->verticalFovDegrees);
    journal.Redo();
    view.SnapToAxis(AxisSnap::Top);
    view.orthoHalfHeight = 7.5f;
    ASSERT_EQ(edit.SetCameraFromView(view), CameraFrameResult::Updated);
    const auto top = BuildEditorRenderSceneSnapshot(scene);
    ASSERT_TRUE(top.snapshot.gameCamera);
    EXPECT_FLOAT_EQ(top.snapshot.gameCamera->orthographicSize, 7.5f);
    EXPECT_EQ(scene.Dimension(), SceneDimension::ThreeD);
}

TEST(SceneDocumentTransactionTests, ChoosingOneCameraPreservesStoredPrimariesAndCanBeUndone)
{
    using namespace SagaEditor;
    SceneDocument scene(TestSourceRoot() / "Samples/StarterArena/Scenes/StarterArena.sagascene");
    ASSERT_TRUE(scene.Load());
    const auto second = scene.DuplicateEntity("main-camera");
    const auto stored = scene.DuplicateEntity("main-camera");
    ASSERT_TRUE(second && stored);
    ASSERT_TRUE(scene.SetPlace(*stored, "ServerStorage"));
    const auto saved = scene.FindEntity(*stored)->components;
    UndoRedoStack journal;
    SceneDocumentTransaction edit(scene, journal);
    EXPECT_EQ(edit.SetCameraFromView(ViewportCamera{}), CameraFrameResult::NeedsPrimary);
    EXPECT_FALSE(edit.SetPrimaryCamera(*stored));
    EXPECT_FALSE(edit.SetPrimaryCamera("ground"));
    EXPECT_FALSE(journal.CanUndo());
    ASSERT_TRUE(edit.SetPrimaryCamera(*second));
    EXPECT_EQ(scene.CameraTarget().entityId, *second);
    EXPECT_FALSE(edit.SetPrimaryCamera(*second));
    const auto* copy = scene.FindEntity(*stored);
    ASSERT_NE(copy, nullptr);
    ASSERT_EQ(copy->components.size(), saved.size());
    for (std::size_t i = 0; i < saved.size(); ++i)
        EXPECT_EQ(copy->components[i].canonicalProperties, saved[i].canonicalProperties);
    journal.Undo();
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_EQ(scene.CameraTarget().kind, SceneCameraTarget::Kind::NeedsPrimary);
    journal.Redo();
    EXPECT_EQ(scene.CameraTarget().entityId, *second);
}

TEST(SceneDocumentTransactionTests, InvalidCameraOrSingularParentDoesNotWriteOrPush)
{
    using namespace SagaEditor;
    SceneDocument scene(TestSourceRoot() / "Samples/StarterArena/Scenes/StarterArena.sagascene");
    ASSERT_TRUE(scene.Load());
    SceneTransformReadModel rig;
    rig.scale = {1, 0, 1};
    ASSERT_TRUE(scene.SetTransform("starter-arena", rig));
    const auto revision = scene.Snapshot().inMemoryRevision;
    UndoRedoStack journal;
    SceneDocumentTransaction edit(scene, journal);
    ViewportCamera view;
    EXPECT_EQ(edit.SetCameraFromView(view), CameraFrameResult::InvalidParent);
    view.SnapToAxis(AxisSnap::Front);
    view.orthoHalfHeight = 0;
    EXPECT_EQ(edit.SetCameraFromView(view), CameraFrameResult::InvalidView);
    EXPECT_FALSE(journal.CanUndo());
    EXPECT_EQ(scene.Snapshot().inMemoryRevision, revision);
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

// The packager and the runtime play these components, so a scene that uses
// them has to open in the editor as well.
TEST(SceneDocumentTransactionTests, PhysicsAndLocalLightComponentsOpenAndAreChecked)
{
    const auto problem = [](const std::string& component) -> std::string
    {
        const auto path = WriteScene("component", (R"({"schemaVersion":2,"sceneId":"main","entities":[
            {"entityId":"crate","name":"Crate","components":[)" + component + "]}]}").c_str());
        SagaEditor::SceneDocument document(path);
        const bool loaded = document.Load();
        std::filesystem::remove(path);
        if (loaded) return {};
        const auto& diagnostics = document.Diagnostics();
        return diagnostics.empty() ? "no diagnostic" : diagnostics.front().code;
    };
    const std::string body = R"({"type":"RigidBody","bodyType":"Dynamic","mass":2,"linearDamping":0,"angularDamping":0.1,"gravityScale":-1,"fixedRotation":false})";
    const std::string collider = R"({"type":"Collider","shape":"Box","size":[1,2,1],"center":[0,1,0],"friction":0.5,"restitution":0,"isTrigger":false,"layer":3})";
    const std::string point = R"({"type":"PointLight","color":[1,1,1],"intensity":5,"range":10})";
    const std::string spot = R"({"type":"SpotLight","color":[1,1,1],"intensity":5,"range":10,"innerConeDegrees":20,"outerConeDegrees":40})";
    EXPECT_EQ(problem(body + "," + collider + "," + point), "");
    EXPECT_EQ(problem(spot), "");

    const auto with = [](std::string text, const std::string& from, const std::string& to)
    {
        return text.replace(text.find(from), from.size(), to);
    };
    EXPECT_EQ(problem(with(body, R"("mass":2)", R"("mass":0)")), "Scene.RigidBodyInvalid");
    EXPECT_EQ(problem(with(body, "Dynamic", "Floating")), "Scene.RigidBodyInvalid");
    EXPECT_EQ(problem(with(collider, "[1,2,1]", "[1,0,1]")), "Scene.ColliderInvalid");
    EXPECT_EQ(problem(with(collider, R"("layer":3)", R"("layer":3.5)")), "Scene.ColliderInvalid");
    EXPECT_EQ(problem(with(collider, R"("isTrigger":false,)", "")), "Scene.ColliderInvalid");
    EXPECT_EQ(problem(with(point, R"("range":10)", R"("range":0)")), "Scene.LocalLightInvalid");
    EXPECT_EQ(problem(with(spot, R"("outerConeDegrees":40)", R"("outerConeDegrees":10)")), "Scene.LocalLightInvalid");
    EXPECT_EQ(problem(point + "," + spot), "Scene.LocalLightDuplicate");
}

TEST(SceneDocumentTransactionTests, EverySampleSceneOpens)
{
    std::size_t opened = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(TestSourceRoot() / "Samples"))
    {
        if (entry.path().extension() != ".sagascene") continue;
        SagaEditor::SceneDocument document(entry.path());
        const bool loaded = document.Load();
        std::string problems;
        for (const auto& diagnostic : document.Diagnostics())
            problems += "\n  " + diagnostic.code + ": " + diagnostic.message;
        EXPECT_TRUE(loaded) << entry.path() << problems;
        ++opened;
    }
    EXPECT_GE(opened, 4U);
}

TEST(SceneDocumentTransactionTests, EveryReadyMadeObjectIsAValidSceneEntity)
{
    const auto path = std::filesystem::temp_directory_path() /
        ("saga-scene-presets-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    // An old scene moves up a version for the components it needs; a
    // schema 3 scene gives every object its kind.
    for (const char* scene : {R"({"schemaVersion":1,"sceneId":"main","entities":[]})",
                              R"({"schemaVersion":3,"sceneId":"main","dimension":"3D","entities":[]})"})
    {
        std::ofstream(path) << scene;
        SagaEditor::SceneDocument document(path);
        ASSERT_TRUE(document.Load());
        SagaEditor::UndoRedoStack journal;
        SagaEditor::SceneDocumentTransaction transaction(document, journal);
        ASSERT_FALSE(SagaEditor::BuiltinSceneObjectPresets().empty());
        for (const auto& preset : SagaEditor::BuiltinSceneObjectPresets())
        {
            const auto created = transaction.CreateEntity(preset.displayName, std::nullopt,
                                                          preset.componentsJson, preset.kind);
            ASSERT_TRUE(created.has_value()) << preset.id;
            const auto* entity = document.FindEntity(*created);
            ASSERT_NE(entity, nullptr);
            EXPECT_TRUE(entity->transform.has_value()) << preset.id;
            EXPECT_EQ(entity->name, preset.displayName);
            if (document.HasPlaces()) EXPECT_EQ(entity->kind, preset.kind) << preset.id;
        }
        (void)document.DiscardRecovery();
    }
    EXPECT_NE(SagaEditor::FindSceneObjectPreset("camera"), nullptr);
    EXPECT_EQ(SagaEditor::FindSceneObjectPreset("nope"), nullptr);
    std::filesystem::remove(path);
}

TEST(SceneDocumentTransactionTests, EveryGamePieceComesWithItsOwnBehavior)
{
    const auto path = std::filesystem::temp_directory_path() /
        ("saga-scene-pieces-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    std::ofstream(path) << R"({"schemaVersion":1,"sceneId":"main","entities":[]})";
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    SagaEditor::UndoRedoStack journal;
    SagaEditor::SceneDocumentTransaction transaction(document, journal);
    ASSERT_FALSE(SagaEditor::BuiltinGameplayPieces().empty());
    for (const auto& piece : SagaEditor::BuiltinGameplayPieces())
    {
        // The script's class is the behavior the object runs.
        const auto declared = SagaEditor::BehaviorIdsDeclaredIn(piece.scriptSource);
        ASSERT_EQ(declared.size(), 1u) << piece.id;
        EXPECT_EQ(SagaEditor::BehaviorIdFromClassName(
            std::filesystem::path(piece.scriptFileName).stem().string()), declared.front()) << piece.id;
        EXPECT_FALSE(piece.description.empty()) << piece.id;

        // Two of the same piece: each object gets its own attachment, and
        // the placeholder never reaches the scene.
        for (int copy = 0; copy < 2; ++copy)
        {
            const auto created = transaction.CreateEntity(piece.displayName, std::nullopt, piece.componentsJson);
            ASSERT_TRUE(created.has_value()) << piece.id;
            EXPECT_EQ(journal.GetUndoLabel(), "Create Entity") << "one step to undo";
            const auto* entity = document.FindEntity(*created);
            ASSERT_NE(entity, nullptr);
            EXPECT_TRUE(entity->transform.has_value()) << piece.id;
            const auto behavior = std::find_if(entity->components.begin(), entity->components.end(),
                [](const auto& component) { return component.type == "BehaviorAttachment"; });
            ASSERT_NE(behavior, entity->components.end()) << piece.id;
            EXPECT_NE(behavior->canonicalProperties.find(declared.front()), std::string::npos) << piece.id;
            EXPECT_NE(behavior->canonicalProperties.find("attachment://" + *created + "/"), std::string::npos)
                << behavior->canonicalProperties;
            EXPECT_EQ(behavior->canonicalProperties.find("{entity}"), std::string::npos);
        }
    }
    // Coins and doors look for "player": the first Player gets that id.
    EXPECT_NE(document.FindEntity("player"), nullptr);
    EXPECT_NE(SagaEditor::FindGameplayPiece("coin"), nullptr);
    // A small game needs no code: a start, things to collect, dangers and a finish.
    EXPECT_EQ(SagaEditor::BuiltinGameplayPieces().size(), 12u);
    for (const char* id : {"checkpoint", "goal", "lava", "chaser", "jump-pad", "speed-pad"})
        EXPECT_NE(SagaEditor::FindGameplayPiece(id), nullptr) << id;
    EXPECT_EQ(SagaEditor::FindGameplayPiece("nope"), nullptr);
    std::filesystem::remove(path);
}

TEST(SceneDocumentTransactionTests, ThePlayerAddsMoveControlsOnlyOnce)
{
    const std::string map = R"({"actions":[{"actionId":"Interact","bindings":[{"control":"E","device":"Keyboard","displayName":"Keyboard E"}],"displayName":"Interact","runtimeRole":"Gameplay"}],"inputMapId":"game.input","schemaVersion":1})";
    const auto withMove = SagaEditor::InputMapWithMoveAction(map);
    ASSERT_TRUE(withMove.has_value());
    EXPECT_NE(withMove->find("\"Interact\""), std::string::npos) << "the old action stays";
    EXPECT_NE(withMove->find("\"Move\""), std::string::npos);
    EXPECT_NE(withMove->find("\"Axis2D\""), std::string::npos);
    EXPECT_FALSE(SagaEditor::InputMapWithMoveAction(*withMove).has_value()) << "added once";
    EXPECT_FALSE(SagaEditor::InputMapWithMoveAction("not json").has_value());
    // A key the game already uses for something else stays with it.
    const auto taken = SagaEditor::InputMapWithMoveAction(
        R"({"actions":[{"actionId":"Jump","bindings":[{"control":"W","device":"Keyboard","displayName":"Keyboard W"}],"displayName":"Jump","runtimeRole":"Gameplay"}],"inputMapId":"game.input","schemaVersion":1})");
    ASSERT_TRUE(taken.has_value());
    EXPECT_EQ(std::count(taken->begin(), taken->end(), 'W'), 2) << "only Jump's W and \"Keyboard W\" remain";
    EXPECT_FALSE(SagaEditor::InputMapWithMoveAction("{}").has_value());
}

TEST(SceneDocumentTransactionTests, PlayShowsTheKeysThatMoveThePlayer)
{
    const std::string map = R"({"actions":[{"actionId":"Interact","bindings":[{"control":"E","device":"Keyboard","displayName":"Keyboard E"}],"displayName":"Interact","runtimeRole":"Gameplay"}],"inputMapId":"game.input","schemaVersion":1})";
    const auto interact = SagaEditor::PlayControlsFromInputMap(map);
    EXPECT_EQ(interact.keys, (std::vector<std::string>{"E"})) << "without Move, the first action with keys";
    EXPECT_EQ(interact.words, "to interact");
    const auto withMove = SagaEditor::InputMapWithMoveAction(map);
    ASSERT_TRUE(withMove.has_value());
    const auto move = SagaEditor::PlayControlsFromInputMap(*withMove);
    EXPECT_EQ(move.keys, (std::vector<std::string>{"W", "A", "S", "D"}));
    EXPECT_EQ(move.words, "or arrow keys to move");
    EXPECT_TRUE(SagaEditor::PlayControlsFromInputMap("not json").keys.empty());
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

    auto expected = before;
    for (const auto& preset : SagaEditor::BuiltinComponentPresets())
    {
        if (preset.type == "Joint2D")
        {
            EXPECT_FALSE(transaction.AddComponent(*id, preset.componentJson));
            continue;
        }
        ASSERT_TRUE(transaction.AddComponent(*id, preset.componentJson)) << preset.type;
        ++expected;
        // One component of each type.
        EXPECT_FALSE(transaction.AddComponent(*id, preset.componentJson)) << preset.type;
    }
    EXPECT_EQ(componentCount(), expected);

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
    EXPECT_EQ(componentCount(), expected - 1);

    journal.Undo(); // remove
    EXPECT_EQ(componentCount(), expected);
    journal.Undo(); // property
    entity = document.FindEntity(*id);
    const auto restored = std::find_if(entity->components.begin(), entity->components.end(),
        [](const auto& component) { return component.type == "DirectionalLight"; });
    EXPECT_EQ(restored->canonicalProperties.find("2.5"), std::string::npos);
    std::filesystem::remove(path);
}

TEST(SceneDocumentTransactionTests, AFlatObjectCanHaveSeveralUndoableJoints)
{
    using namespace SagaEditor;
    const auto path = WriteScene("flat-joints",
        R"({"schemaVersion":3,"sceneId":"flat","dimension":"2D","entities":[]})");
    SceneDocument scene(path);
    ASSERT_TRUE(scene.Load());
    UndoRedoStack journal;
    SceneDocumentTransaction edit(scene, journal);
    const auto id = edit.CreateEntity("Lamp", std::nullopt, "[]");
    ASSERT_TRUE(id.has_value());
    const auto& presets = BuiltinComponentPresets();
    const auto joint = std::find_if(presets.begin(), presets.end(),
        [](const auto& preset) { return preset.type == "Joint2D"; });
    ASSERT_NE(joint, presets.end());
    const auto count = [&] { return scene.FindEntity(*id)->components.size(); };
    const auto before = count();
    ASSERT_TRUE(edit.AddComponent(*id, joint->componentJson));
    ASSERT_TRUE(edit.AddComponent(*id, joint->componentJson));
    EXPECT_EQ(count(), before + 2);
    journal.Undo();
    EXPECT_EQ(count(), before + 1);
    journal.Redo();
    EXPECT_EQ(count(), before + 2);
    std::filesystem::remove(path);
}

TEST(SceneDocumentTransactionTests, AnObjectRunsSeveralBehaviorsEachEditedAndRemovedAlone)
{
    const auto path = std::filesystem::temp_directory_path() /
        ("saga-scene-behaviors-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    std::ofstream(path) << R"({"schemaVersion":1,"sceneId":"main","entities":[]})";
    SagaEditor::SceneDocument document(path);
    ASSERT_TRUE(document.Load());
    SagaEditor::UndoRedoStack journal;
    SagaEditor::SceneDocumentTransaction transaction(document, journal);
    const auto id = transaction.CreateEntity("Door", std::nullopt, "[]");
    ASSERT_TRUE(id.has_value());
    const auto opener = SagaEditor::PlanNewBehavior("door opener", *id);
    const auto sound = SagaEditor::PlanNewBehavior("door sound", *id);
    const auto behaviors = [&]
    {
        std::vector<std::string> found;
        for (const auto& component : document.FindEntity(*id)->components)
            if (component.type == "BehaviorAttachment") found.push_back(component.canonicalProperties);
        return found;
    };

    ASSERT_TRUE(transaction.AddComponent(*id, SagaEditor::NewBehaviorAttachmentJson(opener)));
    ASSERT_TRUE(transaction.AddComponent(*id, SagaEditor::NewBehaviorAttachmentJson(sound)));
    ASSERT_EQ(behaviors().size(), 2u);
    // The same script twice on one object is refused.
    EXPECT_FALSE(transaction.AddComponent(*id, SagaEditor::NewBehaviorAttachmentJson(opener)));
    auto twin = opener;
    twin.attachmentId += "-again";
    EXPECT_FALSE(transaction.AddComponent(*id, SagaEditor::NewBehaviorAttachmentJson(twin)));
    EXPECT_EQ(behaviors().size(), 2u);

    // An edit names its behavior and leaves the other one as it was.
    ASSERT_TRUE(transaction.SetComponentProperty(*id, "BehaviorAttachment", "enabled", "false",
                                                 sound.attachmentId));
    auto now = behaviors();
    EXPECT_NE(now[0].find("\"enabled\":true"), std::string::npos) << now[0];
    EXPECT_NE(now[1].find("\"enabled\":false"), std::string::npos) << now[1];

    ASSERT_TRUE(transaction.RemoveComponent(*id, "BehaviorAttachment", opener.attachmentId));
    now = behaviors();
    ASSERT_EQ(now.size(), 1u);
    EXPECT_NE(now[0].find(sound.attachmentId), std::string::npos);
    EXPECT_FALSE(transaction.RemoveComponent(*id, "BehaviorAttachment", opener.attachmentId));
    journal.Undo();
    EXPECT_EQ(behaviors().size(), 2u);
    std::filesystem::remove(path);
}
