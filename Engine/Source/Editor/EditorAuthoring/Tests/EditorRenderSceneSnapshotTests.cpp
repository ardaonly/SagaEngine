// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"
#include "TestSourceRoot.h"

#include <gtest/gtest.h>

#include <algorithm>

TEST(EditorRenderSceneSnapshotTests, PrimaryCameraTracksParentAndLensWithoutChangingTheDocument)
{
    SagaEditor::SceneDocument scene(TestSourceRoot() /
        "Samples/StarterArena/Scenes/StarterArena.sagascene");
    ASSERT_TRUE(scene.Load());
    SagaEditor::EditorRenderSceneSnapshotBuilder builder;
    const auto revision = scene.Snapshot().inMemoryRevision;
    const auto first = builder.Build(scene);
    ASSERT_TRUE(first.Succeeded());
    ASSERT_TRUE(first.snapshot.gameCamera);
    EXPECT_EQ(scene.Snapshot().inMemoryRevision, revision);
    EXPECT_FLOAT_EQ(first.snapshot.gameCamera->verticalFovDegrees, 60.0f);
    EXPECT_FLOAT_EQ(first.snapshot.gameCamera->orthographicSize, 0.0f);
    EXPECT_FLOAT_EQ(first.snapshot.gameCamera->nearClip, 0.1f);
    EXPECT_FLOAT_EQ(first.snapshot.gameCamera->farClip, 200.0f);

    SagaEditor::SceneTransformReadModel parent;
    parent.position = {2, 1, -1};
    parent.rotation = {0, 0, .7071067811865476, .7071067811865476};
    ASSERT_TRUE(scene.SetTransform("starter-arena", parent));
    const auto moved = builder.Build(scene);
    ASSERT_TRUE(moved.snapshot.gameCamera);
    EXPECT_EQ(builder.LastPropertyParseCount(), 0u);
    EXPECT_EQ(moved.snapshot.gameCamera->worldTransform,
              SagaEditor::SceneEntityWorldTransform(scene, "main-camera"));
    EXPECT_NE(moved.snapshot.gameCamera->worldTransform, first.snapshot.gameCamera->worldTransform);

    ASSERT_TRUE(scene.SetDimension(SagaEditor::SceneDimension::TwoD));
    ASSERT_TRUE(scene.SetComponentProperty("main-camera", "Camera", "orthographicSize", "1.95"));
    const auto flat = builder.Build(scene);
    ASSERT_TRUE(flat.snapshot.gameCamera);
    EXPECT_FLOAT_EQ(flat.snapshot.gameCamera->orthographicSize, 1.95f);
    ASSERT_TRUE(scene.SetDimension(SagaEditor::SceneDimension::ThreeD));
    const auto perspective = builder.Build(scene);
    ASSERT_TRUE(perspective.snapshot.gameCamera);
    EXPECT_FLOAT_EQ(perspective.snapshot.gameCamera->orthographicSize, 0.0f);
}

TEST(EditorRenderSceneSnapshotTests, CameraPreviewRequiresOnePrimaryInWorld)
{
    SagaEditor::SceneDocument scene(TestSourceRoot() /
        "Samples/StarterArena/Scenes/StarterArena.sagascene");
    ASSERT_TRUE(scene.Load());
    SagaEditor::EditorRenderSceneSnapshotBuilder builder;
    ASSERT_TRUE(builder.Build(scene).snapshot.gameCamera);
    ASSERT_TRUE(scene.SetComponentProperty("main-camera", "Camera", "primary", "false"));
    EXPECT_FALSE(builder.Build(scene).snapshot.gameCamera);
    ASSERT_TRUE(scene.SetComponentProperty("main-camera", "Camera", "primary", "true"));
    const auto copy = scene.DuplicateEntity("main-camera");
    ASSERT_TRUE(copy);
    const auto ambiguous = builder.Build(scene);
    EXPECT_TRUE(ambiguous.Succeeded());
    EXPECT_FALSE(ambiguous.snapshot.gameCamera);
    ASSERT_TRUE(scene.SetPlace(*copy, "ServerStorage"));
    EXPECT_TRUE(builder.Build(scene).snapshot.gameCamera);
    ASSERT_TRUE(scene.DeleteEntities({"main-camera"}));
    EXPECT_FALSE(builder.Build(scene).snapshot.gameCamera);
}

TEST(EditorRenderSceneSnapshotTests, RebuildsOnlyAffectedWorldTransforms)
{
    SagaEditor::SceneDocument scene(TestSourceRoot() /
        "Samples/StarterArena/Scenes/StarterArena.sagascene");
    ASSERT_TRUE(scene.Load());
    SagaEditor::EditorRenderSceneSnapshotBuilder builder;
    const auto check = [&](std::size_t expected)
    {
        const auto cached = builder.Build(scene);
        ASSERT_TRUE(cached.Succeeded());
        EXPECT_EQ(builder.LastWorldRebuildCount(), expected);
        const auto fresh = SagaEditor::BuildEditorRenderSceneSnapshot(scene);
        ASSERT_TRUE(fresh.Succeeded());
        ASSERT_EQ(cached.snapshot.entities.size(), fresh.snapshot.entities.size());
        for (std::size_t i = 0; i < fresh.snapshot.entities.size(); ++i)
            EXPECT_EQ(cached.snapshot.entities[i].worldTransform, fresh.snapshot.entities[i].worldTransform);
        ASSERT_TRUE(cached.snapshot.directionalLight);
        ASSERT_TRUE(fresh.snapshot.directionalLight);
        EXPECT_EQ(cached.snapshot.directionalLight->direction, fresh.snapshot.directionalLight->direction);
    };
    check(scene.Entities().size());
    check(0);
    ASSERT_TRUE(scene.RenameEntity("door-root", "Renamed door"));
    check(0);
    SagaEditor::SceneTransformReadModel edit;
    edit.position = {4, 2, 1};
    ASSERT_TRUE(scene.SetTransform("door-mesh", edit));
    check(1);
    edit.scale = {-2, 3, 1};
    ASSERT_TRUE(scene.SetTransform("door-root", edit));
    check(2);
    ASSERT_TRUE(scene.SetParent("door-mesh", std::string("door-frame")));
    check(1);
    edit.rotation = {0, 0, 1, 0};
    ASSERT_TRUE(scene.SetTransform("starter-arena", edit));
    check(scene.Entities().size());
    check(0);
}

TEST(EditorRenderSceneSnapshotTests, BuildsStableHierarchyAndLogicalRenderIdentities)
{
    SagaEditor::SceneDocument scene(TestSourceRoot() /
        "Samples/StarterArena/Scenes/StarterArena.sagascene");
    ASSERT_TRUE(scene.Load());
    const auto result = SagaEditor::BuildEditorRenderSceneSnapshot(scene);
    ASSERT_TRUE(result.Succeeded());
    ASSERT_EQ(result.snapshot.entities.size(), 3U);
    EXPECT_EQ(result.snapshot.entities[0].sceneEntityId, "door-frame");
    EXPECT_EQ(result.snapshot.entities[1].sceneEntityId, "door-mesh");
    EXPECT_EQ(result.snapshot.entities[1].meshArtifactId, "starter-arena.door.mesh");
    EXPECT_FLOAT_EQ(result.snapshot.entities[1].worldTransform.position.y, 1.0f);
    ASSERT_TRUE(result.snapshot.directionalLight.has_value());
    EXPECT_TRUE(result.snapshot.directionalLight->castsShadows);
    EXPECT_FALSE(result.snapshot.revisionHash.empty());
}

TEST(EditorRenderSceneSnapshotTests, MovementReusesPropertiesButRecomputesChildPoses)
{
    SagaEditor::SceneDocument scene(TestSourceRoot() /
        "Samples/StarterArena/Scenes/StarterArena.sagascene");
    ASSERT_TRUE(scene.Load());
    SagaEditor::EditorRenderSceneSnapshotBuilder builder;
    const auto first = builder.Build(scene);
    ASSERT_TRUE(first.Succeeded());
    ASSERT_EQ(first.snapshot.entities.size(), 3u);
    EXPECT_GT(builder.LastPropertyParseCount(), 0u);
    SagaEditor::SceneTransformReadModel parent;
    parent.position = {11, 7, 3};
    ASSERT_TRUE(scene.SetTransform("door-root", parent));
    const auto moved = builder.Build(scene);
    ASSERT_TRUE(moved.Succeeded());
    EXPECT_EQ(builder.LastPropertyParseCount(), 0u);
    EXPECT_NE(first.snapshot.revisionHash, moved.snapshot.revisionHash);
    const auto fresh = SagaEditor::BuildEditorRenderSceneSnapshot(scene);
    ASSERT_TRUE(fresh.Succeeded());
    ASSERT_EQ(moved.snapshot.entities.size(), fresh.snapshot.entities.size());
    ASSERT_EQ(moved.snapshot.entities.size(), 3u);
    for (std::size_t i = 0; i < moved.snapshot.entities.size(); ++i)
    {
        const auto& actual = moved.snapshot.entities[i];
        const auto& expected = fresh.snapshot.entities[i];
        EXPECT_EQ(actual.sceneEntityId, expected.sceneEntityId);
        EXPECT_EQ(actual.worldTransform, expected.worldTransform);
        EXPECT_EQ(actual.meshArtifactId, expected.meshArtifactId);
        EXPECT_EQ(actual.materialArtifactId, expected.materialArtifactId);
    }
    EXPECT_NE(first.snapshot.entities[1].worldTransform, moved.snapshot.entities[1].worldTransform);
    EXPECT_EQ(moved.snapshot.entities[1].worldTransform,
              SagaEditor::SceneEntityWorldTransform(scene, "door-mesh"));
}

TEST(EditorRenderSceneSnapshotTests, LightRotationIsLiveAndUnusedMeshPropertiesAreEvicted)
{
    SagaEditor::EditorRenderSceneSnapshotBuilder builder;
    SagaEditor::SceneDocument arena(TestSourceRoot() /
        "Samples/StarterArena/Scenes/StarterArena.sagascene");
    SagaEditor::SceneDocument scene(TestSourceRoot() /
        "Samples/EmptyProject/Scenes/Main.sagascene");
    ASSERT_TRUE(arena.Load());
    ASSERT_TRUE(scene.Load());
    ASSERT_TRUE(builder.Build(arena).Succeeded());
    const auto first = builder.Build(scene);
    ASSERT_TRUE(first.Succeeded());
    ASSERT_TRUE(first.snapshot.directionalLight);
    SagaEditor::SceneTransformReadModel sun;
    sun.rotation = {0, 0, .7071067811865476, .7071067811865476};
    ASSERT_TRUE(scene.SetTransform("sun", sun));
    const auto changed = builder.Build(scene);
    ASSERT_TRUE(changed.Succeeded());
    ASSERT_TRUE(changed.snapshot.directionalLight);
    EXPECT_EQ(builder.LastPropertyParseCount(), 0u);
    EXPECT_EQ(changed.snapshot.directionalLight->direction,
        SagaEditor::SceneEntityWorldTransform(scene, "sun").rotation.Rotate({0,-1,0}));
    EXPECT_EQ(changed.snapshot.directionalLight->intensity, first.snapshot.directionalLight->intensity);
    ASSERT_TRUE(builder.Build(arena).Succeeded());
    EXPECT_GT(builder.LastPropertyParseCount(), 0u);
}

TEST(EditorRenderSceneSnapshotTests, ViewportAndSnapshotAgreeOnShear)
{
    SagaEditor::SceneDocument scene(TestSourceRoot() /
        "Samples/StarterArena/Scenes/StarterArena.sagascene");
    ASSERT_TRUE(scene.Load());
    SagaEditor::SceneTransformReadModel root, joint, leaf;
    root.scale = {2,1,1};
    joint.rotation = {0,0,.382683432365,.923879532511};
    leaf.position = {1,0,0};
    ASSERT_TRUE(scene.SetTransform("starter-arena", root));
    ASSERT_TRUE(scene.SetTransform("door-root", joint));
    ASSERT_TRUE(scene.SetTransform("door-mesh", leaf));
    const auto result = SagaEditor::BuildEditorRenderSceneSnapshot(scene);
    ASSERT_TRUE(result.Succeeded());
    ASSERT_EQ(result.snapshot.entities.size(), 3u);
    const auto& world = result.snapshot.entities[1].worldTransform;
    EXPECT_EQ(world, SagaEditor::SceneEntityWorldTransform(scene, "door-mesh"));
    EXPECT_NEAR(world.position.x, 1.41421356f, 1.e-5f);
    EXPECT_NEAR(world.position.y, .70710678f, 1.e-5f);
    EXPECT_NEAR(world.TransformPoint({1,0,0}).y, 1.41421356f, 1.e-5f);
}

TEST(EditorRenderSceneSnapshotTests, RootLightLookupMatchesSnapshotWithRoundedRotation)
{
    SagaEditor::SceneDocument scene(TestSourceRoot() /
        "Samples/EmptyProject/Scenes/Main.sagascene");
    ASSERT_TRUE(scene.Load());
    const auto snapshot = SagaEditor::BuildEditorRenderSceneSnapshot(scene);
    ASSERT_TRUE(snapshot.Succeeded());
    ASSERT_TRUE(snapshot.snapshot.directionalLight);
    const auto light = SagaEditor::SceneEntityWorldTransform(scene, "sun");
    EXPECT_EQ(light.rotation.Rotate({0,-1,0}), snapshot.snapshot.directionalLight->direction);
    EXPECT_EQ(SagaEditor::SceneEntityWorldTransform(scene, "missing"),
              SagaEngine::Math::AffineTransform{});
}

TEST(EditorRenderSceneSnapshotTests, SpritesDrawTheirPictureInTheirLayerWithTheirColorAndFlip)
{
    SagaEditor::SceneDocument scene(TestSourceRoot() /
        "Samples/StarterArena/Scenes/StarterArena.sagascene");
    ASSERT_TRUE(scene.Load());
    ASSERT_TRUE(scene.SetDimension(SagaEditor::SceneDimension::TwoD));
    const auto id = scene.CreateEntity("Hero", std::nullopt,
        R"([{"type":"Transform","position":[1,2,0],"rotation":[0,0,0,1],"scale":[2,2,1]},)"
        R"({"type":"Sprite","spriteAssetId":"saga.primitive.sprite-circle","color":[1,0.5,0.25,1],)"
        R"("flipX":true,"flipY":false,"layer":"Foreground","order":7}])", "Sprite");
    ASSERT_TRUE(id);
    EXPECT_EQ(scene.FindEntity(*id)->kind, "Sprite");
    SagaEditor::EditorRenderSceneSnapshotBuilder builder;
    const auto built = builder.Build(scene);
    ASSERT_TRUE(built.Succeeded()) << built.diagnostics.front();
    EXPECT_TRUE(built.snapshot.twoDimensional);
    const auto found = std::find_if(built.snapshot.entities.begin(), built.snapshot.entities.end(),
        [&](const auto& entity) { return entity.sceneEntityId == *id; });
    ASSERT_NE(found, built.snapshot.entities.end());
    EXPECT_EQ(found->meshArtifactId, "saga.primitive.sprite-circle.mesh");
    EXPECT_EQ(found->materialArtifactId, "saga.primitive.sprite-circle.material");
    EXPECT_EQ(found->sortLayer, 2);
    EXPECT_EQ(found->sortOrder, 7);
    EXPECT_FLOAT_EQ(found->color[1], 0.5f);
    // Flipped across: the picture is mirrored where it stands.
    EXPECT_FLOAT_EQ(found->worldTransform.position.x, 1.0f);
    EXPECT_LT(found->worldTransform.TransformPoint({1.0f, 0.0f, 0.0f}).x, 1.0f);

    // A Sprite and a Shape on one object is refused.
    EXPECT_FALSE(scene.AddComponent(*id,
        R"({"type":"MeshRenderer","meshAssetId":"saga.primitive.cube.mesh","materialAssetId":"saga.primitive.cube.material"})"));
    EXPECT_FALSE(scene.SetComponentProperty(*id, "Sprite", "layer", "\"Sky\""));
    EXPECT_FALSE(scene.SetComponentProperty(*id, "Sprite", "order", "1.5"));
    ASSERT_TRUE(scene.SetComponentProperty(*id, "Sprite", "layer", "\"Background\""));
    const auto rebuilt = builder.Build(scene);
    const auto again = std::find_if(rebuilt.snapshot.entities.begin(), rebuilt.snapshot.entities.end(),
        [&](const auto& entity) { return entity.sceneEntityId == *id; });
    ASSERT_NE(again, rebuilt.snapshot.entities.end());
    EXPECT_EQ(again->sortLayer, 0);

    // Seen from above, how low a sprite stands decides what it is drawn over:
    // at 2 meters up it is behind one at 1 meter, whatever their orders.
    ASSERT_TRUE(scene.SetComponentProperty(*id, "Sprite", "sortByY", "true"));
    const auto other = scene.CreateEntity("Tree", std::nullopt,
        R"([{"type":"Transform","position":[0,1,0],"rotation":[0,0,0,1],"scale":[1,1,1]},)"
        R"({"type":"Sprite","spriteAssetId":"saga.primitive.sprite-square","color":[1,1,1,1],)"
        R"("flipX":false,"flipY":false,"layer":"Background","order":-5,"sortByY":true}])", "Sprite");
    ASSERT_TRUE(other);
    const auto above = builder.Build(scene);
    const auto drawn = [&](const std::string& entityId)
    {
        return std::find_if(above.snapshot.entities.begin(), above.snapshot.entities.end(),
            [&](const auto& entity) { return entity.sceneEntityId == entityId; });
    };
    ASSERT_NE(drawn(*id), above.snapshot.entities.end());
    ASSERT_NE(drawn(*other), above.snapshot.entities.end());
    EXPECT_LT(drawn(*id)->sortOrder, drawn(*other)->sortOrder);
    ASSERT_TRUE(scene.DeleteEntities({*other}));

    // A flipbook plays on the sprite; it names a clip it has.
    EXPECT_FALSE(scene.AddComponent(*id,
        R"({"type":"SpriteAnimation","playing":"run","followMotion":true,"faceMovement":true,)"
        R"("clips":[{"name":"idle","frames":["saga.primitive.sprite-circle"],"framesPerSecond":8,"loop":true}]})"));
    EXPECT_TRUE(scene.AddComponent(*id,
        R"({"type":"SpriteAnimation","playing":"idle","followMotion":true,"faceMovement":true,)"
        R"("clips":[{"name":"idle","frames":["saga.primitive.sprite-circle","saga.primitive.sprite-square"],)"
        R"("framesPerSecond":8,"loop":true}]})"));
    EXPECT_FALSE(scene.SetComponentProperty(*id, "SpriteAnimation", "clips", "[]"));
    // And never on an object with no sprite.
    EXPECT_FALSE(scene.AddComponent("main-camera",
        R"({"type":"SpriteAnimation","playing":"idle","followMotion":false,"faceMovement":false,)"
        R"("clips":[{"name":"idle","frames":["saga.primitive.sprite-circle"],"framesPerSecond":8,"loop":true}]})"));
}

TEST(EditorRenderSceneSnapshotTests, FoldlightDepthOnlyMovesTheMeshAndFacingOnlyAppliesTo3DSprites)
{
    using namespace SagaEditor;
    SceneDocument scene(TestSourceRoot() / "Samples/Empty2DProject/Scenes/Main.sagascene");
    ASSERT_TRUE(scene.Load());
    const auto model = scene.CreateEntity("Model", std::nullopt,
        R"([{"type":"Transform","position":[2,3,0],"rotation":[0,0,0,1],"scale":[1,1,1]},)"
        R"({"type":"MeshRenderer","meshAssetId":"saga.primitive.cube.mesh","materialAssetId":"saga.primitive.cube.material"}])",
        "Part");
    ASSERT_TRUE(model);
    const auto sprite = scene.CreateEntity("Hero", *model,
        R"([{"type":"Transform","position":[0,1,0],"rotation":[0,0,0,1],"scale":[1,1,1]},)"
        R"({"type":"Sprite","spriteAssetId":"saga.primitive.sprite-square","color":[1,1,1,1],)"
        R"("flipX":true,"flipY":false,"layer":"Middle","order":0}])", "Sprite");
    ASSERT_TRUE(sprite);
    constexpr auto depth = R"({"type":"Foldlight","depth":-2})";
    constexpr auto facing = R"({"type":"Foldlight","upright":true})";
    EXPECT_FALSE(scene.AddComponent(*sprite, depth));
    EXPECT_FALSE(scene.AddComponent(*model, facing));
    ASSERT_TRUE(scene.AddComponent(*model, depth));
    const auto flat = BuildEditorRenderSceneSnapshot(scene);
    ASSERT_TRUE(flat.Succeeded());
    ASSERT_EQ(flat.snapshot.entities.size(), 2u);
    for (const auto& draw : flat.snapshot.entities)
    {
        EXPECT_FLOAT_EQ(draw.worldTransform.position.z, draw.sceneEntityId == *model ? -2.f : 0.f);
        EXPECT_EQ(draw.facing, SpriteFacing::Fixed);
    }
    EXPECT_DOUBLE_EQ(scene.FindEntity(*model)->transform->position[2], 0);
    ASSERT_TRUE(scene.RemoveComponent(*model, "Foldlight"));
    ASSERT_TRUE(scene.SetDimension(SceneDimension::ThreeD));
    EXPECT_FALSE(scene.AddComponent(*model, facing));
    ASSERT_TRUE(scene.AddComponent(*sprite, facing));
    const auto check = [&](SpriteFacing expected)
    {
        const auto view = BuildEditorRenderSceneSnapshot(scene);
        ASSERT_TRUE(view.Succeeded());
        const auto& draws = view.snapshot.entities;
        const auto found = std::find_if(draws.begin(), draws.end(),
            [&](const auto& draw) { return draw.sceneEntityId == *sprite; });
        ASSERT_NE(found, draws.end());
        EXPECT_EQ(found->facing, expected);
        EXPECT_LT(found->worldTransform.xAxis.x, 0.f);
    };
    check(SpriteFacing::Upright);
    ASSERT_TRUE(scene.SetComponentProperty(*sprite, "Foldlight", "upright", "false"));
    check(SpriteFacing::Screen);
}
