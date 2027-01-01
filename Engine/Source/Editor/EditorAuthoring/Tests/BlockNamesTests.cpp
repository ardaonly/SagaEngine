// SPDX-License-Identifier: MPL-2.0
/// @file BlockNamesTests.cpp
/// @brief Which boxes of a block name something, what a project offers for
///        them, and when a written name is wrong.

#include "SagaEditor/VisualBlocks/BlockNames.h"

#include "EditorDocumentWorkspaceTestsSupport.h"
#include "SagaEditor/VisualBlocks/BehaviorBlocksController.h"

#include <gtest/gtest.h>

#include <algorithm>

using namespace EditorDocumentWorkspaceTestsSupport;
using SagaEditor::BlockName;
using SagaEditor::BlockNameKind;

namespace
{
BlockNameKind KindOf(const char* templateId, const char* slot, const char* kind = "Text")
{
    SagaEditor::BehaviorBlockSlot box;
    box.name = slot;
    box.kind = kind;
    return SagaEditor::BlockNameKindOf(templateId, box);
}

std::vector<BlockName> Names(std::initializer_list<const char*> names)
{
    std::vector<BlockName> known;
    for (const char* name : names)
    {
        BlockName entry;
        entry.name = name;
        known.push_back(std::move(entry));
    }
    return known;
}

/// The suggestion, "?" when the name is wrong and nothing is close, "" when it is fine.
std::string Suggested(BlockNameKind kind, const char* written, const std::vector<BlockName>& known)
{
    const auto problem = SagaEditor::CheckBlockName(kind, written, known);
    if (!problem) return {};
    return problem->suggestion.empty() ? "?" : problem->suggestion;
}

std::vector<std::string> Offered(const std::vector<BlockName>& names)
{
    std::vector<std::string> offered;
    for (const auto& name : names)
        if (name.offered) offered.push_back(name.name);
    return offered;
}

const BlockName* Find(const std::vector<BlockName>& names, const std::string& name)
{
    const auto found = std::find_if(names.begin(), names.end(), [&](const BlockName& entry) { return entry.name == name; });
    return found == names.end() ? nullptr : &*found;
}

std::string Sprite(const char* id, const char* name, const char* clip, const char* second = nullptr)
{
    const auto one = [](const char* clipName)
    {
        return std::string(R"({"name":")") + clipName +
            R"(","frames":["saga.primitive.sprite-circle","saga.primitive.sprite-square"],"framesPerSecond":8,"loop":true})";
    };
    return std::string(R"({"entityId":")") + id + R"(","name":")" + name + R"(","components":[)"
        R"({"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]},)"
        R"({"type":"Sprite","spriteAssetId":"saga.primitive.sprite-circle","color":[1,1,1,1],"flipX":false,)"
        R"("flipY":false,"layer":"Middle","order":0},)"
        R"({"type":"SpriteAnimation","playing":")" + clip + R"(","followMotion":false,"faceMovement":false,"clips":[)" +
        one(clip) + (second ? "," + one(second) : std::string{}) + "]}]}";
}

struct BlockNamesProject : testing::Test
{
    const fs::path root = FixtureRoot();
    std::shared_ptr<FakeProjectClient> client = std::make_shared<FakeProjectClient>();
    SagaEditor::EditorDocumentWorkspace workspace{client};

    void SetUp() override
    {
        Write(root / "Scenes/Main.sagascene", R"({"schemaVersion":2,"sceneId":"main","entities":[)" +
            Sprite("front-door", "Front Door", "open") + "," + Sprite("hero", "Hero", "run", "jump") + "]}");
        Write(root / "Scenes/House.sagascene", R"({"schemaVersion":2,"sceneId":"scene-house","entities":[)" +
            Sprite("cat", "Cat", "sleep") + "]}");
        Write(root / "Project.sagaproj",
              R"({"audioBanks":[{"id":"sounds","kind":"audio-bank","path":"Content/Audio/sounds.bank.json"}]})");
        Write(root / "Content/Audio/sounds.bank.json",
              R"({"version":1,"events":{"door-creak":{"clips":["door-creak.wav"]}}})");
        Write(root / "Shipped/saga.bank.json",
              R"({"version":1,"events":{"saga.coin":{"clips":["coin.wav"]},"saga.win":{"clips":["win.wav"]}}})");
        client->result = ProjectResult(root);
        client->result.project.sources.insert(client->result.project.sources.begin() + 1,
            {"scene", "scene-house", "scene", "Scenes/House.sagascene", root / "Scenes/House.sagascene"});
        ASSERT_TRUE(workspace.OpenProject(root));
        ASSERT_EQ(workspace.Scenes().size(), 2u);
    }
    void TearDown() override { fs::remove_all(root); }

    std::vector<BlockName> Read(BlockNameKind kind, const std::string& selected = {}) const
    { return SagaEditor::ProjectBlockNames(workspace, kind, selected, root / "Shipped"); }
};
} // namespace

TEST(BlockNamesTests, ABoxSaysWhatItNames)
{
    EXPECT_EQ(KindOf("game.load-scene", "name"), BlockNameKind::Scene);
    EXPECT_EQ(KindOf("game.load-scene-at", "name"), BlockNameKind::Scene);
    EXPECT_EQ(KindOf("api:M:SagaEngine.Scripting.ScriptSubscene.Open(System.String,System.String)", "scene"),
              BlockNameKind::Scene);
    EXPECT_EQ(KindOf("api:M:SagaEngine.Scripting.ScriptAudio.PlayMusic(System.String,System.Single)", "music"),
              BlockNameKind::Sound);
    EXPECT_EQ(KindOf("api:M:SagaEngine.Scripting.SagaScript.PlaySound(System.String)", "sound"), BlockNameKind::Sound);
    EXPECT_EQ(KindOf("control.if-near", "target"), BlockNameKind::Object);
    EXPECT_EQ(KindOf("replay.play", "ghost"), BlockNameKind::Object);
    EXPECT_EQ(KindOf("looks.play-animation", "clip"), BlockNameKind::Animation);
    // Names the creator makes up, and boxes that hold C#.
    EXPECT_EQ(KindOf("variable.shared-set", "name"), BlockNameKind::None);
    EXPECT_EQ(KindOf("game.say", "message"), BlockNameKind::None);
    EXPECT_EQ(KindOf("control.if-near", "target", "Expression"), BlockNameKind::None);
    EXPECT_EQ(SagaEditor::ValueNameKindOf("value.distance"), BlockNameKind::Object);
    EXPECT_EQ(SagaEditor::ValueNameKindOf("value.shared"), BlockNameKind::None);
}

TEST(BlockNamesTests, AWrongNameIsMetWithTheOneThatWasMeant)
{
    const auto clips = Names({"Run", "Jump", "Idle"});
    EXPECT_EQ(Suggested(BlockNameKind::Animation, "Run", clips), "");
    EXPECT_EQ(Suggested(BlockNameKind::Animation, "Rum", clips), "Run");
    EXPECT_EQ(Suggested(BlockNameKind::Animation, "run", clips), "Run") << "a game tells capitals apart";
    EXPECT_EQ(Suggested(BlockNameKind::Animation, "Jupm", clips), "Jump") << "two letters swapped";
    EXPECT_EQ(Suggested(BlockNameKind::Animation, "explode", clips), "?");
    EXPECT_EQ(Suggested(BlockNameKind::Animation, "", clips), "") << "an empty box is not finished yet";
    EXPECT_EQ(Suggested(BlockNameKind::Animation, "Run", {}), "") << "nothing to compare with";
    EXPECT_EQ(Suggested(BlockNameKind::None, "Rum", clips), "");
}

TEST(BlockNamesTests, ASceneIsFoundTheWayAGameFindsIt)
{
    const auto scenes = Names({"Level1", "Level2"});
    EXPECT_EQ(Suggested(BlockNameKind::Scene, "Level 2", scenes), "");
    EXPECT_EQ(Suggested(BlockNameKind::Scene, "level2", scenes), "");
    EXPECT_EQ(Suggested(BlockNameKind::Scene, "Levle2", scenes), "Level2");
    EXPECT_EQ(Suggested(BlockNameKind::Scene, "Credits", scenes), "?");
}

TEST(BlockNamesTests, AnObjectThatMayBeMadeWhilePlayingIsNotWrong)
{
    auto objects = Names({"player", "front-door", "enemy-1"});
    objects[1].label = "Front Door";
    EXPECT_EQ(Suggested(BlockNameKind::Object, "Player", objects), "player") << "ids are written in small letters";
    EXPECT_EQ(Suggested(BlockNameKind::Object, "Front Door", objects), "front-door");
    EXPECT_EQ(Suggested(BlockNameKind::Object, "Dragon", objects), "") << "a script may spawn it";
    EXPECT_EQ(Suggested(BlockNameKind::Object, "enemy-2", objects), "") << "another number is another object";
}

TEST_F(BlockNamesProject, TheProjectOffersWhatItHas)
{
    EXPECT_EQ(Offered(Read(BlockNameKind::Scene)), (std::vector<std::string>{"Main", "House"}));
    EXPECT_EQ(Suggested(BlockNameKind::Scene, "scene-house", Read(BlockNameKind::Scene)), "") << "a scene's id works too";

    EXPECT_EQ(Offered(Read(BlockNameKind::Sound)),
              (std::vector<std::string>{"door-creak", "saga.coin", "saga.win"}))
        << "Saga's own sounds play before the project has them";

    const auto objects = Read(BlockNameKind::Object);
    EXPECT_EQ(Offered(objects), (std::vector<std::string>{"front-door", "hero"})) << "the open scene's";
    ASSERT_NE(Find(objects, "front-door"), nullptr);
    EXPECT_EQ(Find(objects, "front-door")->label, "Front Door");
    EXPECT_NE(Find(objects, "cat"), nullptr) << "known, as a script may run in the other scene";
}

TEST_F(BlockNamesProject, TheSelectedObjectsAnimationsComeAlone)
{
    EXPECT_EQ(Offered(Read(BlockNameKind::Animation)), (std::vector<std::string>{"open", "run", "jump"}));
    const auto own = Read(BlockNameKind::Animation, "hero");
    EXPECT_EQ(Offered(own), (std::vector<std::string>{"run", "jump"}));
    EXPECT_EQ(Suggested(BlockNameKind::Animation, "sleep", own), "") << "another scene's object has it";
    const auto* run = Find(own, "run");
    ASSERT_NE(run, nullptr);
    EXPECT_EQ(run->note, "Hero");
    EXPECT_EQ(run->frames.size(), 2u);
    EXPECT_DOUBLE_EQ(run->framesPerSecond, 8.0);
}
