// SPDX-License-Identifier: MPL-2.0
/// @file CharacterPartTests.cpp
/// @brief An animated character from its file to the scene, the names blocks
///        offer and the pictures of its animations.

#include "SagaEditor/Kit/CharacterPicture.h"

#include "EditorDocumentWorkspaceTestsSupport.h"
#include "SagaEditor/VisualBlocks/BlockNames.h"
#include "TestSourceRoot.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace EditorDocumentWorkspaceTestsSupport;
using Json = nlohmann::json;
using SagaEditor::CharacterPose;

namespace
{
struct CharacterPartTest : testing::Test
{
    const fs::path root = FixtureRoot();
    SagaEditor::KitItem part;
    std::vector<std::string> omissions;

    void SetUp() override
    {
        const auto glb = Read(TestSourceRoot() / "Tests/Fixtures/Models/Hero.glb");
        ASSERT_FALSE(glb.empty());
        std::string problem;
        auto read = SagaEditor::ImportModelPartBytes("Hero.glb", {glb.begin(), glb.end()}, nullptr, problem, {}, &omissions);
        ASSERT_TRUE(read) << problem;
        part = std::move(*read);
    }
    void TearDown() override { fs::remove_all(root); }

    void WriteModels() const
    {
        for (const auto& model : part.models)
            Write(root / "Content/Models" / model.id / "model.asset.json", model.assetJson);
    }

    CharacterPose Pose(const char* clip, int step) const
    { return {part.models.front().id + ".rig", clip, step, 12, {part.models[0].id, part.models[1].id}}; }
};
} // namespace

TEST_F(CharacterPartTest, AGlbBringsItsSurfacesItsJointsAndItsAnimations)
{
    EXPECT_EQ(part.displayName, "Hero");
    EXPECT_FALSE(part.fits2D);
    ASSERT_EQ(part.objects.size(), 3u) << "the character, and a child for its body and its hat";
    ASSERT_EQ(part.models.size(), 2u);
    EXPECT_EQ(part.objects[1].parent, std::optional<std::size_t>{0});
    EXPECT_EQ(part.objects[2].parent, std::optional<std::size_t>{0});

    Json animation;
    for (const auto& component : Json::parse(part.objects[0].componentsJson))
        if (component["type"] == "CharacterAnimation") animation = component;
    ASSERT_TRUE(animation.is_object());
    EXPECT_EQ(animation["rigAssetId"], part.models[0].id + ".rig");
    EXPECT_EQ(animation["playing"], "Walk");
    ASSERT_EQ(animation["clips"].size(), 2u);
    EXPECT_EQ(animation["clips"][1], (Json{{"name", "Attack"}, {"loop", false}}));

    const auto body = Json::parse(part.models[0].assetJson), hat = Json::parse(part.models[1].assetJson);
    EXPECT_TRUE(body["geometry"].contains("jointsU8") && hat["geometry"].contains("weightsF32"));
    EXPECT_TRUE(body.contains("rig"));
    EXPECT_FALSE(hat.contains("rig")) << "the joints are kept once";
}

TEST_F(CharacterPartTest, APoseIsWrittenAsOneTextAndReadBack)
{
    auto pose = Pose("Walk", 3);
    pose.clip = "two\nlines";
    EXPECT_EQ(SagaEditor::ParseCharacterFrame(SagaEditor::CharacterFrame(pose)), pose);
    EXPECT_FALSE(SagaEditor::ParseCharacterFrame("saga.primitive.sprite-circle"));
    EXPECT_FALSE(SagaEditor::ParseCharacterFrame("character\nx.rig\n12\n12\n1\nx\nWalk")) << "past its last step";
    EXPECT_FALSE(SagaEditor::ParseCharacterFrame("character\nx.rig\n0\n12\n2\nx\n"));
}

TEST_F(CharacterPartTest, TheProjectsOwnFileDrawsEachMomentOfAnAnimation)
{
    WriteModels();
    const auto rig = SagaEditor::ReadProjectRig(root, part.models[0].id + ".rig");
    ASSERT_TRUE(rig);
    EXPECT_EQ(rig->clips.size(), 2u);
    EXPECT_FALSE(SagaEditor::ReadProjectRig(root, part.models[1].id + ".rig"));
    EXPECT_FALSE(SagaEditor::ReadProjectRig(root, "../Project.rig"));

    SagaEditor::PictureMeshes meshes(nullptr, root, nullptr);
    SagaEditor::CharacterPictures pictures(root, meshes);
    const auto first = pictures.Render(Pose("Attack", 0), 48), later = pictures.Render(Pose("Attack", 9), 48);
    ASSERT_TRUE(first && later);
    EXPECT_EQ(first->rgba8.size(), 48u * 48u * 4u);
    EXPECT_NE(first->rgba8, later->rgba8) << "the head turned";
    const auto again = pictures.Render(Pose("Attack", 0), 48);
    ASSERT_TRUE(again);
    EXPECT_EQ(again->rgba8, first->rgba8) << "drawing one moment leaves the others alone";
    EXPECT_FALSE(pictures.Render(Pose("Swim", 0), 48));
}

TEST_F(CharacterPartTest, TheScriptOfAPlayerIsOfferedTheAnimationsOfTheModelBelowIt)
{
    WriteModels();
    auto entities = Json::array();
    const auto add = [&](const std::string& id, const std::string& parent, const std::string& components)
    {
        Json entity = {{"entityId", id}, {"name", id}, {"components", Json::parse(components)}};
        if (!parent.empty()) entity["parentEntityId"] = parent;
        entities.push_back(std::move(entity));
    };
    add("player", {}, R"([{"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}])");
    add("hero", "player", part.objects[0].componentsJson);
    add("body", "hero", part.objects[1].componentsJson);
    add("hat", "hero", part.objects[2].componentsJson);
    Write(root / "Scenes/Main.sagascene", Json{{"schemaVersion", 2}, {"sceneId", "main"}, {"entities", entities}}.dump());
    auto client = std::make_shared<FakeProjectClient>();
    client->result = ProjectResult(root);
    SagaEditor::EditorDocumentWorkspace workspace{client};
    ASSERT_TRUE(workspace.OpenProject(root));
    ASSERT_TRUE(workspace.ActiveScene()) << "the scene with a character is valid";

    const auto names = SagaEditor::ProjectBlockNames(workspace, SagaEditor::BlockNameKind::Animation, "player", {});
    ASSERT_EQ(names.size(), 2u);
    EXPECT_EQ(names[0].name, "Walk");
    EXPECT_TRUE(names[0].offered);
    EXPECT_EQ(names[1].name, "Attack");
    ASSERT_EQ(names[1].frames.size(), 12u);
    EXPECT_EQ(SagaEditor::ParseCharacterFrame(names[1].frames[9]), Pose("Attack", 9));
}
