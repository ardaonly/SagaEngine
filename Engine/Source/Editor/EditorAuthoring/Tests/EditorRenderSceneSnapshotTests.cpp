// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"
#include "TestSourceRoot.h"

#include <gtest/gtest.h>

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
